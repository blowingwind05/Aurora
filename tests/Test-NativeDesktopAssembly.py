# SPDX-License-Identifier: GPL-3.0-only
"""Offline layout fixtures with synthetic executable headers and a mock Mac deployment."""

import importlib.util
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


sys.dont_write_bytecode = True
DESKTOP = Path(__file__).resolve().parents[1] / "desktop"
PACKAGING = DESKTOP / "packaging"
spec = importlib.util.spec_from_file_location("native_assembly", PACKAGING / "Build-NativeDesktop.py")
assembly = importlib.util.module_from_spec(spec)
spec.loader.exec_module(assembly)


def put(root, relative, data=b"fixture"):
    file = root / relative
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_bytes(data)
    return file


def pe(windowed=False):
    dos = bytearray(64)
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 60, 64)
    header = bytearray(24)
    header[:6] = b"PE\0\0\x64\x86"
    struct.pack_into("<H", header, 20, 70)
    optional = bytearray(70)
    optional[:2] = b"\x0b\x02"
    struct.pack_into("<H", optional, 68, 2 if windowed else 3)
    return dos + header + optional + b"Qt5Core.dll\0"


def macho():
    return struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0, 2, 0, 0, 0, 0)


def windows_inputs(root):
    streamer, sunshine, tailscale = (root / name for name in ("streamer", "sunshine", "tailscale"))
    main = put(root, "launcher.exe", pe(windowed=True))
    put(streamer, "AuroraStream.exe", pe())
    put(streamer, "AuroraQtShell.exe", b"obsolete companion")
    put(streamer, "AuroraAgent.exe", b"retired sidecar")
    put(streamer, "portable.dat")
    put(streamer, "ui/stale.txt")
    for module in ("Core", "Gui", "Network", "Qml", "Quick", "QuickControls2", "Widgets"):
        put(streamer, f"Qt5{module}.dll")
    put(streamer, "platforms/qwindows.dll")
    put(streamer, "imageformats/qwebp.dll")
    put(streamer, "QtQuick/Controls.2/qmldir")
    put(sunshine, "AuroraHost.exe", pe())
    put(sunshine, "zlib1.dll")
    put(sunshine, "assets/apps.json")
    put(sunshine, "assets/box.png")
    put(tailscale, "AuroraTailnet.exe", pe())
    for directory in (streamer, sunshine, tailscale):
        put(directory, "licenses/SOURCE.txt")
    return main, streamer, sunshine, tailscale


class AssemblyTest(unittest.TestCase):
    def setUp(self):
        self.workspace = TemporaryDirectory()
        self.addCleanup(self.workspace.cleanup)
        self.root = Path(self.workspace.name)

    def test_windows_fixture_uses_one_deployed_qt_tree(self):
        output = self.root / "Windows portable fixture"
        inputs = windows_inputs(self.root)
        assembly.assemble(output, lambda target: assembly.stage_windows(target, *inputs))
        self.assertTrue((output / "Aurora.exe").is_file())
        self.assertTrue((output / "Components/Host/assets/box.png").is_file())
        self.assertTrue((output / "Components/Stream/imageformats/qwebp.dll").is_file())
        self.assertTrue((output / "ui/desktop/Assets/icons/lucide/monitor.svg").is_file())
        self.assertFalse((output / "ui/docs").exists())
        self.assertFalse((output / "Components/Host/assets/web").exists())
        self.assertTrue((output / "ui/desktop/app/qml/stream/NativeSessionWindow.qml").is_file())
        self.assertFalse((output / "ui/stale.txt").exists())
        streamer = output / "Components/Stream"
        self.assertFalse((streamer / "AuroraQtShell.exe").exists())
        self.assertFalse(list(output.rglob("AuroraAgent.exe")))
        self.assertFalse((output / "Components/Agent").exists())
        self.assertFalse((streamer / "portable.dat").exists())
        self.assertTrue(os.path.samefile(output / "Qt5Core.dll", streamer / "Qt5Core.dll"))
        self.assertIn("Prefix = Components/Stream", (output / "qt.conf").read_text())
        self.assertEqual((inputs[1] / "AuroraQtShell.exe").read_bytes(), b"obsolete companion")
        portable_zip = shutil.make_archive(str(self.root / "portable"), "zip", root_dir=output)
        subprocess.run([sys.executable, str(DESKTOP.parent / "tests/Check-NativeDesktopPackage.py"), portable_zip],
                       check=True)
        with self.assertRaises(FileExistsError):
            assembly.assemble(output, lambda _: self.fail("Existing output was passed to the stager"))

    def test_windows_package_rejects_missing_webp_plugin(self):
        inputs = windows_inputs(self.root)
        (inputs[1] / "imageformats/qwebp.dll").unlink()
        with self.assertRaisesRegex(FileNotFoundError, "qwebp.dll"):
            assembly.assemble(self.root / "Incomplete Windows package",
                              lambda target: assembly.stage_windows(target, *inputs))

    def test_windows_package_rejects_incomplete_sunshine(self):
        for relative in ("zlib1.dll", "assets/box.png"):
            with self.subTest(missing=relative):
                root = self.root / Path(relative).name
                inputs = windows_inputs(root)
                missing = inputs[2] / relative
                missing.unlink()
                output = root / "Incomplete package"
                with self.assertRaises(FileNotFoundError) as error:
                    assembly.assemble(output, lambda target: assembly.stage_windows(target, *inputs))
                self.assertEqual(error.exception.args[0], missing)
                self.assertFalse(output.exists())

    def test_managed_payload_rejects_publication(self):
        inputs = windows_inputs(self.root)
        put(inputs[1], "coreclr.dll")
        output = self.root / "Rejected fixture"
        with self.assertRaises(subprocess.CalledProcessError):
            assembly.assemble(output, lambda target: assembly.stage_windows(target, *inputs))
        self.assertFalse(output.exists())

    def test_mac_fixture_stages_host_after_qt_deployment(self):
        donor = self.root / "Prior Aurora.app"
        contents = donor / "Contents"
        launcher = put(contents, "MacOS/AuroraQtShell", macho())
        put(contents, "MacOS/Aurora", b"obsolete managed launcher")
        put(contents, "MacOS/AuroraAgent", macho())
        for path in ("MacOS/AuroraStream", "MacOS/AuroraTailnet", "Helpers/AuroraHost.app/Contents/MacOS/AuroraHost"):
            put(contents, path, macho())
        put(contents, "Frameworks/QtCore.framework/Versions/A/QtCore")
        if os.name != "nt":
            (contents / "Frameworks/QtCore.framework/QtCore").symlink_to("Versions/A/QtCore")
        for path in ("PlugIns/platforms/libqcocoa.dylib", "Resources/qml/QtQuick/qmldir",
                     "Resources/qt.conf", "Resources/AuroraStreamBrand.png", "Resources/Tailscale/licenses/SOURCE.txt",
                     "Resources/ThirdParty/Moonlight/SOURCE.txt", "Helpers/AuroraHost.app/Contents/Resources/assets/apps.json",
                     "Helpers/AuroraHost.app/Contents/Resources/assets/box.png",
                     "Helpers/AuroraHost.app/Contents/Resources/licenses/SOURCE.txt"):
            put(contents, path)
        host_id = {"CFBundleIdentifier": "org.aurora-remote.desktop.host", "CFBundleExecutable": "AuroraHost"}
        put(contents, "Helpers/AuroraHost.app/Contents/Info.plist", plistlib.dumps(host_id))

        def mock_macdeployqt(bundle):
            staged = bundle / "Contents"
            self.assertEqual((staged / "MacOS/Aurora").read_bytes(), macho())
            self.assertFalse((staged / "Helpers").exists())
            self.assertTrue((staged / "Resources/ui/desktop/app/qml/Main.qml").exists())

        output = self.root / "Aurora.app"
        assembly.assemble(output, lambda bundle: assembly.stage_macos(bundle, launcher, donor, "arm64", mock_macdeployqt))
        result = output / "Contents"
        self.assertEqual((result / "Info.plist").read_bytes(), (PACKAGING / "Info.plist").read_bytes())
        self.assertTrue((result / "Helpers/AuroraHost.app/Contents/MacOS/AuroraHost").is_file())
        host_assets = result / "Helpers/AuroraHost.app/Contents/Resources/assets"
        self.assertTrue((host_assets / "box.png").is_file())
        resources = output / "Contents/Resources"
        self.assertEqual((resources / "Aurora.icns").read_bytes(),
                         (assembly.DESKTOP / "Assets/Aurora-mac-Dock-77.icns").read_bytes())
        self.assertTrue((resources / "ui/desktop/Assets/icons/lucide/monitor.svg").is_file())
        self.assertFalse((resources / "ui/docs").exists())
        self.assertFalse((host_assets / "web").exists())
        self.assertFalse((result / "MacOS/AuroraAgent").exists())
        self.assertFalse((result / "MacOS/AuroraQtShell").exists())
        self.assertEqual((contents / "MacOS/Aurora").read_bytes(), b"obsolete managed launcher")
        if os.name != "nt":
            self.assertTrue((result / "Frameworks/QtCore.framework/QtCore").is_symlink())

        missing = contents / "Helpers/AuroraHost.app/Contents/Resources/assets/box.png"
        missing.unlink()
        incomplete = self.root / "Incomplete Aurora.app"
        with self.assertRaises(FileNotFoundError) as error:
            assembly.assemble(incomplete, lambda bundle: assembly.stage_macos(bundle, launcher, donor, "arm64", mock_macdeployqt))
        self.assertEqual(error.exception.args[0], missing)
        self.assertFalse(incomplete.exists())


if __name__ == "__main__":
    unittest.main()
