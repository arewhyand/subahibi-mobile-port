"""Verify the unsigned native iPhone package before it leaves the build host."""

import argparse
import hashlib
import plistlib
from pathlib import Path, PurePosixPath
import struct
import zipfile


APP = PurePosixPath("Payload/Subahibi.app")
FONT_ASSETS = {"ipag.ttf", "IPA_Font_License_Agreement_v1.0.txt"}
# The unsigned iPhone bundle needs only compiled code and app presentation assets.
APP_FILES = {
    "AppIcon60x60@2x.png", "AppIcon76x76@2x~ipad.png", "Assets.car", "Info.plist",
    "PkgInfo", "Subahibi", "game-install.html", "story_haptic_cues.inc",
}
IPHONE_ORIENTATIONS = (
    "UIInterfaceOrientationPortrait",
    "UIInterfaceOrientationLandscapeLeft",
    "UIInterfaceOrientationLandscapeRight",
)


def verify_executable(binary):
    header = struct.Struct("<8I")
    if len(binary) < header.size:
        raise ValueError("Truncated Mach-O")
    magic, cpu, _, file_type, count, size, _, _ = header.unpack_from(binary)
    if magic != 0xFEEDFACF or cpu != 0x0100000C or file_type != 2:
        raise ValueError("Expected a native ARM64 Mach-O executable")
    end = header.size + size
    position = header.size
    if end > len(binary):
        raise ValueError("Truncated Mach-O load commands")
    platform = None
    for _ in range(count):
        if position + 8 > end:
            raise ValueError("Truncated Mach-O load command")
        command, length = struct.unpack_from("<II", binary, position)
        if length < 8 or position + length > end:
            raise ValueError("Invalid Mach-O load command length")
        if command == 0x32 and length >= 24:  # LC_BUILD_VERSION
            platform = struct.unpack_from("<I", binary, position + 8)[0]
        position += length
    if position != end or platform != 2:  # PLATFORM_IOS
        raise ValueError("Expected an iPhoneOS device executable")


def verify(ipa):
    with zipfile.ZipFile(ipa) as package:
        if package.testzip() is not None:
            raise ValueError("Invalid IPA member checksum")
        names = package.namelist()
        if len(names) != len(set(names)):
            raise ValueError("Duplicate IPA paths")
        allowed = {f"{APP.parent}/", f"{APP}/"} | {str(APP / name) for name in APP_FILES | FONT_ASSETS}
        unexpected = set(names) - allowed
        if unexpected:
            raise ValueError(f"Unexpected IPA content: {min(unexpected)}")
        if str(APP / "game-install.html") not in names:
            raise ValueError("Missing local installation page")
        for name in sorted(FONT_ASSETS):
            if str(APP / name) not in names:
                raise ValueError(f"Missing bundled font resource: {name}")
        info = plistlib.loads(package.read(str(APP / "Info.plist")))
        if info.get("CFBundleIdentifier") != "org.subahibi.mobile":
            raise ValueError("Unexpected iPhone bundle identifier")
        if info.get("CFBundleDisplayName") != "SubaHibi":
            raise ValueError("Unexpected iPhone Home Screen name")
        if info.get("CFBundleExecutable") != "Subahibi" or not info.get("UIFileSharingEnabled"):
            raise ValueError("Unexpected iPhone executable or missing Files support")
        if info.get("MinimumOSVersion") != "17.0":
            raise ValueError("Unexpected iPhone deployment target")
        orientation_key = "UISupportedInterfaceOrientations"
        orientations = next((info[orientation_key + suffix] for suffix in
                             ("-iphoneos~iphone", "~iphone", "-iphoneos", "")
                             if orientation_key + suffix in info), None)
        if not isinstance(orientations, list) or not all(value in orientations for value in IPHONE_ORIENTATIONS):
            raise ValueError("Expected iPhone portrait and both landscape orientations")
        verify_executable(package.read(str(APP / info["CFBundleExecutable"])))
    return info


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipa", type=Path)
    args = parser.parse_args()
    try:
        info = verify(args.ipa)
    except (KeyError, OSError, ValueError, zipfile.BadZipFile) as error:
        raise SystemExit(str(error)) from None
    print(f'{info["CFBundleIdentifier"]} {info["CFBundleShortVersionString"]} '
          f'({info["CFBundleVersion"]}), arm64 iphoneos, iOS {info.get("MinimumOSVersion", "unknown")}+')
    print(f"SHA-256 {hashlib.sha256(args.ipa.read_bytes()).hexdigest()}")
