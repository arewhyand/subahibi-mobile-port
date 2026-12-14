"""Build an offline SubaHibi APK from the shared OpenBGI source."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "local"
ANDROID = ROOT / "native" / "android"
DEPENDENCIES = {
    "sdl": "98d1f3a45aae568ccd6ed5fec179330f47d4d356",
    "freetype": "42608f77f20749dd6ddc9e0536788eaad70ea4b5",
}
ABI_BUILDS = {
    "x86_64": ("native-x86", 2, 62),
    "arm64-v8a": ("native-arm", 2, 183),
    "armeabi-v7a": ("native-arm32", 1, 40),
}
NATIVE_LIBRARIES = ("libmain.so", "libSDL2.so")
FONT_ASSETS = ("ipag.ttf", "IPA_Font_License_Agreement_v1.0.txt")


def android_abis(value):
    abis = value.split("+")
    if any(abi not in ABI_BUILDS for abi in abis) or len(set(abis)) != len(abis):
        raise argparse.ArgumentTypeError("Join distinct Android ABIs with +: " + ", ".join(ABI_BUILDS))
    return value


def check_library(path, abi):
    _, elf_class, machine = ABI_BUILDS[abi]
    with path.open("rb") as library:
        header = library.read(20)
    if (len(header) != 20 or header[:4] != b"\x7fELF" or header[4:6] != bytes((elf_class, 1))
            or struct.unpack_from("<HH", header, 16) != (3, machine)):
        raise ValueError(f"{path} is not a shared library for {abi}")


def run(*args, cwd=ROOT):
    subprocess.run([str(arg) for arg in args], cwd=cwd, check=True)


def revision(path):
    return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=path, text=True).strip()


def verify_unseeded_apk(path, abis):
    """The Android package carries the engine, installer page, icon and notices."""
    base = {
        "AndroidManifest.xml", "resources.arsc", "classes.dex", "assets/game-install.html",
        "assets/licenses/GPL-2.0.txt", "assets/licenses/SDL2.txt", "assets/licenses/FreeType.txt",
    }
    base.update(f"assets/fonts/{name}" for name in FONT_ASSETS)
    native = {f"lib/{abi}/{name}" for abi in abis for name in NATIVE_LIBRARIES}
    with zipfile.ZipFile(path) as package:
        names = package.namelist()
        allowed = base | native
        icons = {name for name in names if name.startswith("res/mipmap-") and
                 name.endswith("/subahibi_icon.png") and name.count("/") == 2}
        if not icons or not allowed.issubset(names) or len(names) != len(set(names)):
            raise ValueError("Invalid Android package contents")
        unexpected = sorted(set(names) - allowed - icons)
        if unexpected:
            raise ValueError(f"Unexpected Android package content: {unexpected[0]}")


def package(args, jni, output):
    ext = ".exe" if os.name == "nt" else ""
    tools = args.sdk / "build-tools/35.0.0"
    android_jar = args.sdk / "platforms/android-35/android.jar"
    java = args.java / "bin"
    classes = output / "classes"
    classes.mkdir(parents=True, exist_ok=True)
    sources = list((ANDROID / "src/main/java").rglob("*.java"))
    sources.extend((args.sdl / "android-project/app/src/main/java").rglob("*.java"))
    run(java / f"javac{ext}", "--release", 17, "-encoding", "UTF-8", "-classpath", android_jar,
        "-d", classes, *sources)
    archive = output / "classes.jar"
    with zipfile.ZipFile(archive, "w") as jar:
        for path in classes.rglob("*.class"):
            jar.write(path, path.relative_to(classes).as_posix())
    run(java / f"java{ext}", "-cp", tools / "lib/d8.jar", "com.android.tools.r8.D8",
        "--lib", android_jar, "--min-api", 28, "--output", output, archive)

    raw = output / "unaligned.apk"
    aligned = output / "aligned.apk"
    resources = output / "resources.zip"
    aapt = tools / f"aapt2{ext}"
    run(aapt, "compile", "--dir", ANDROID / "src/main/res", "-o", resources)
    debug_flags = [] if args.release else ["--debug-mode"]
    run(aapt, "link", "-I", android_jar, "--manifest",
        ANDROID / "src/main/AndroidManifest.xml", "--min-sdk-version", 28, "--target-sdk-version", 35,
        "--version-code", 10005, "--version-name", "1.0.3", *debug_flags, "-o", raw, resources)
    with zipfile.ZipFile(raw, "a") as apk:
        apk.write(output / "classes.dex", "classes.dex")
        apk.write(ROOT / "assets" / "game-install.html", "assets/game-install.html")
        for name in FONT_ASSETS:
            apk.write(ROOT / "assets" / "fonts" / name, f"assets/fonts/{name}")
        for abi in args.abi.split("+"):
            for name in NATIVE_LIBRARIES:
                library = jni / abi / name
                check_library(library, abi)
                apk.write(library, f"lib/{abi}/{name}")
        for source, name in [(ROOT / "LICENSE", "GPL-2.0.txt"),
                             (args.sdl / "LICENSE.txt", "SDL2.txt"),
                             (args.freetype / "docs/FTL.TXT", "FreeType.txt")]:
            apk.write(source, "assets/licenses/" + name)
    verify_unseeded_apk(raw, args.abi.split("+"))
    run(tools / f"zipalign{ext}", "-P", 16, "-f", 4, raw, aligned)

    keystore = BUILD / "debug.keystore"
    if not keystore.exists():
        run(java / f"keytool{ext}", "-genkeypair", "-storetype", "PKCS12", "-keystore", keystore,
            "-storepass", "android", "-alias", "androiddebugkey", "-keyalg", "RSA",
            "-keysize", 2048, "-validity", 10000, "-dname", "CN=Local OpenBGI Debug")
    variant = "release" if args.release else "debug"
    destination = args.output or (BUILD / "artifacts" / f"SubaHibi-{args.abi}-{variant}.apk")
    destination.parent.mkdir(parents=True, exist_ok=True)
    signer = [java / f"java{ext}", "-jar", tools / "lib/apksigner.jar"]
    run(*signer, "sign", "--ks", keystore, "--ks-pass", "pass:android", "--v4-signing-enabled", "false",
        "--out", destination, aligned)
    run(tools / f"zipalign{ext}", "-c", "-P", 16, 4, destination)
    run(*signer, "verify", "--verbose", destination)
    return destination


def build(args):
    source_revision = revision(ROOT)
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT, text=True).strip())
    for name, expected in DEPENDENCIES.items():
        dependency = getattr(args, name)
        if revision(dependency) != expected or subprocess.check_output(
            ["git", "status", "--porcelain"], cwd=dependency, text=True
        ).strip():
            raise ValueError(f"{name} must be clean and pinned to {expected}")

    jni = BUILD / "jni" / args.abi
    for abi in args.abi.split("+"):
        directory, _, _ = ABI_BUILDS[abi]
        output = BUILD / directory
        run(args.cmake, "-S", ANDROID, "-B", output, "-G", "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={args.ninja}",
            f"-DCMAKE_TOOLCHAIN_FILE={args.ndk / 'build/cmake/android.toolchain.cmake'}",
            f"-DANDROID_ABI={abi}", "-DANDROID_PLATFORM=android-28", "-DCMAKE_BUILD_TYPE=Release",
            f"-DSDL2_SOURCE={args.sdl}", f"-DFREETYPE_SOURCE={args.freetype}")
        run(args.cmake, "--build", output, "--parallel", args.jobs)
        lib = jni / abi
        lib.mkdir(parents=True, exist_ok=True)
        for source in (output / NATIVE_LIBRARIES[0], output / "sdl" / NATIVE_LIBRARIES[1]):
            check_library(source, abi)
            shutil.copyfile(source, lib / source.name)
    with tempfile.TemporaryDirectory(prefix="android-package-", dir=BUILD) as scratch:
        destination = package(args, jni, Path(scratch))
    receipt = {
        "source": source_revision,
        "dirty": dirty,
        "dependencies": DEPENDENCIES,
        "abi": args.abi.split("+"),
        "sha256": hashlib.sha256(destination.read_bytes()).hexdigest(),
        "ndk": (args.ndk / "source.properties").read_text().strip(),
    }
    destination.with_suffix(".json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["cmake", "ninja", "ndk", "sdl", "freetype", "sdk", "java"]:
        parser.add_argument(f"--{name}", type=lambda value: Path(value).resolve(strict=True), required=True)
    parser.add_argument("--abi", type=android_abis, default="x86_64",
                        help="Native ABIs joined with +, such as arm64-v8a+armeabi-v7a")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--release", action="store_true", help="Disable Android app debugging")
    parser.add_argument("--output", type=lambda value: Path(value).resolve())
    build(parser.parse_args())
