# SubaHibi for iOS and Android

An unofficial native mobile port of the Windows version of KeroQ's *Wonderful Everyday \~Down the Rabbit-Hole\~*/*Subarashiki Hibi \~Furenzoku Sonzai\~* for Android and iOS devices. Builds upon already existing work by faithfully redesigning and reconfiguring the entirety of the UI and implementing new mobile quality of life features. Play offline using game files from your own installation.

[View image previews](https://imgur.com/a/GhUCQ3h)

[Compatibility](#compatibility) · [iOS](#ios) · [Android](#android) · [Game data](#prepare-and-import-the-game-data) · [Troubleshooting](#troubleshooting-and-updates)

## Features

- **Mobile reading.** Play in portrait or landscape with an adjustable dialogue window, a Full-Page Reader, and a layout editor.
- **Touch and controller controls.** Use touch gestures or a gamepad to navigate menus, the reading dock, and the backlog.
- **Resume at launch.** Open the title screen or resume from the latest compatible numbered save in the active profile.
- **Game Setup.** Import a folder or ZIP with Files, or transfer your installation from a PC over your local network. Optional font imports are available if you have compatible font files.
- **Save transfers.** Import and export native Windows saves and progression for the matching game edition.
- **Story haptics.** Optional vibration feedback on supported devices.

## Compatibility

| Item | Target |
| --- | --- |
| iOS | Version 17 or later on ARM64 devices |
| Android | Android 9 or later. The APK supports ARM64, ARM32, and x86-64. |
| Controllers | Gamepads recognized by Android or iOS. Button prompts support PlayStation, Xbox, Nintendo Switch, and generic layouts. |
| Phone resolutions | The layout scales to the screen. Example portrait sizes are 720 × 1440, 750 × 1334, 1080 × 1920, 1170 × 2532, and 1320 × 2868 pixels. |
| Orientation | Portrait, landscape left, and landscape right |

| Windows edition | Language and content |
| --- | --- |
| Steam | The stock English release works with its original content. |
| Steam with the official Full Content Patch | English, with the content supplied by a complete, supported Full Content Patch installation. |
| Full Voice HD Edition | English with the supported FVHD patch. Game Setup also recognizes original Japanese FVHD installations. |

Each Steam configuration and each supported FVHD language uses a separate save profile.

## Installation

[Latest release and SHA-256 checksums](https://github.com/arewhyand/subahibi-mobile-port/releases/latest)

### iOS

Download the [iOS IPA](https://github.com/arewhyand/subahibi-mobile-port/releases/download/v1.0.3/SubaHibi-1.0.3-build3-iOS.ipa) and sign it during installation.

1. Install [Sideloadly](https://sideloadly.io/) on a Mac or Windows PC. Follow its Windows prerequisites if applicable.
2. Connect and unlock your device. Accept the computer trust prompt if it appears.
3. Select the device in Sideloadly, drop in the IPA, and click **Start** with the Apple Account you use for signing.
4. If prompted, follow Apple’s [Developer Mode instructions](https://developer.apple.com/documentation/xcode/enabling-developer-mode-on-a-device).

Use the same signing account and app identifier when applying an update. The [Sideloadly FAQ](https://sideloadly.io/faq.html) explains free-account renewal and Wi-Fi sideloading.

### Android

Download the [Android APK](https://github.com/arewhyand/subahibi-mobile-port/releases/download/v1.0.3/SubaHibi-1.0.3-build3-Android.apk), open it on your device, and follow the installer. Back up your saves before uninstalling, since uninstalling removes the app’s private data.

### Prepare and import the game data

1. On your PC, find the folder containing the game’s original archives. Keep the folder structure intact. For English FVHD, retain the patch’s loose bootstrap and its complete `Script/CVTD` and `Graphic/CVTD` folders. For patched Steam, prepare one complete installation with the patch applied.
2. On your phone or tablet, open **Game Setup** and choose one of these methods.
   - **Import game folder.** Select the installation folder in Files.
   - **Import Game ZIP.** Select a ZIP containing that folder and its archived resources.
   - **Install from PC.** Open the address shown in Game Setup on a PC on the same local network and follow the transfer page.
3. Use **Check files** to confirm the detected edition, then select **Start**.

Game Setup makes its own copy of the required files. Leave enough free space for the copy and, if applicable, the source ZIP. Once setup is complete, the app follows **Resume at Launch** in **Options / Config**. To change the installation, go to **Options / Config → Tools → Return to Game Setup**.

## Troubleshooting and updates

- **Files are missing or the edition looks wrong.** Select **Check files**. For Steam, use a complete stock installation or a complete patched copy. For English FVHD, keep the loose translation files alongside the original archives.
- **Dialogue fonts.** Steam and FVHD use the bundled IPA Gothic font on Android and iOS. It keeps English word spacing consistent across devices in the dialogue box and the Full-Page Reader. If words look crowded, open the font menu in **Game Setup** and select **Use default fonts**. To use your own copy of MS Gothic or another font, select **Choose dialogue font**.
- **Saves and unlocks.** Open **Options / Config → Tools → Save Transfers**. **Export Save** keeps the checkpoint and chapter read history together. Use **Import Save** to load a matching numbered `.sud` file into a slot. Use the separate progress transfer for `BGI.gdb`, which carries whole-profile progress and unlocks.
- **Updates.** Keep your installed app and signing identity when updating. Export your saves and progress first if you need to reinstall or change signing accounts.
- **Reporting an issue.** Include your app build, device, OS, orientation, source game edition, patch or language, and steps to reproduce. Keep game files and personal saves private.

## Credits and licenses

This port builds on [OpenBGI by Cytlan and contributors](https://github.com/Cytlan/openbgi), the [Apple port by galhack](https://github.com/galhack/Subahibi_iOS), and the [Android port by nurwed](https://github.com/nurwed/openbgi-subahibi-android). The Full Voice HD English translation and bonus translations are separate projects.

*Wonderful Everyday* is a KeroQ title. The app contains the runtime and its own interface resources. Game data, translations, optional commercial fonts, saves, and unlock progress come from your own files.

[GPL-2.0 license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)

OpenAI Codex and Anthropic Claude was used in the development of this application.
