"""Exercise iPhone orientation validation without Xcode or game resources."""

from pathlib import Path
import plistlib
import struct
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from verify_ipa import APP, FONT_ASSETS, IPHONE_ORIENTATIONS, verify


class IPhoneOrientationsTest(unittest.TestCase):
    def setUp(self):
        workspace = TemporaryDirectory()
        self.addCleanup(workspace.cleanup)
        self.ipa = Path(workspace.name) / "Subahibi-ios.ipa"
        source = Path(__file__).resolve().parents[2] / "app/Resources/Info.plist"
        self.info = plistlib.loads(source.read_bytes())
        self.info.update(CFBundleIdentifier="org.subahibi.mobile", CFBundleExecutable="Subahibi",
                         MinimumOSVersion="17.0")

    def verify_info(self, unexpected=None, omit=None):
        # One LC_BUILD_VERSION command for an ARM64 iPhoneOS executable.
        binary = struct.pack("<14I", 0xFEEDFACF, 0x0100000C, 0, 2, 1, 24, 0, 0,
                             0x32, 24, 2, 0x00110000, 0x001A0200, 0)
        with ZipFile(self.ipa, "w") as package:
            package.writestr(str(APP / "Info.plist"), plistlib.dumps(self.info))
            package.writestr(str(APP / "Subahibi"), binary)
            package.writestr(str(APP / "game-install.html"), '<html lang="en"></html>')
            for name in FONT_ASSETS - {omit}:
                package.writestr(str(APP / name), b"QA font resource")
            if unexpected is not None:
                package.writestr(str(APP / unexpected), b"qa marker")
        return verify(self.ipa)

    def test_current_manifest_supports_the_three_iphone_orientations(self):
        self.verify_info()

    def test_package_requires_the_bundled_fonts_and_license(self):
        for name in FONT_ASSETS:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Missing bundled font resource"):
                self.verify_info(omit=name)

    def test_package_rejects_game_and_profile_data(self):
        for member in ("BGI.gdb", "UserData/slot.sud", "Imported Game/system.arc",
                       "preview-fvhd-en/settings.json", "Data/game.zip", "Config.json", "slot-backup"):
            with self.subTest(member=member), self.assertRaisesRegex(ValueError, "Unexpected IPA content"):
                self.verify_info(member)

    def test_portrait_on_ipad_does_not_satisfy_the_iphone_check(self):
        self.info["UISupportedInterfaceOrientations"] = list(IPHONE_ORIENTATIONS[1:])
        with self.assertRaisesRegex(ValueError, "iPhone portrait and both landscape"):
            self.verify_info()

    def test_iphone_specific_settings_are_verified(self):
        for suffix in ("~iphone", "-iphoneos", "-iphoneos~iphone"):
            with self.subTest(suffix=suffix):
                key = "UISupportedInterfaceOrientations" + suffix
                self.info[key] = list(IPHONE_ORIENTATIONS[1:])
                with self.assertRaisesRegex(ValueError, "iPhone portrait and both landscape"):
                    self.verify_info()
                self.info[key] = list(IPHONE_ORIENTATIONS)
                self.verify_info()
                del self.info[key]


if __name__ == "__main__":
    unittest.main()
