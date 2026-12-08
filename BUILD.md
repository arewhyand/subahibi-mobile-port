# Build SubaHibi from source

## Android

Install Java 17, Android SDK Platform 35 and Build Tools 35.0.0, the Android NDK, CMake, and Ninja. Clone SDL and FreeType and check out the pinned revisions listed in [tools/build_android.py](tools/build_android.py). Run that script with the dependency paths and with --abi arm64-v8a+armeabi-v7a+x86_64 --release. The script writes the signed APK under local/artifacts, using a local signing key to allow future updates from the same build machine.

## iOS

On a Mac with the full Xcode installation and Python 3, run tools/apple/build_ipa.sh ios from the repository root. The script uses pinned XcodeGen and writes build/Subahibi-ios.ipa. Sign the IPA when sideloading it. See the [installation guide](README.md#ios-and-ipados).
