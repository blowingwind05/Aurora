# SPDX-License-Identifier: GPL-3.0-only
"""Cross-platform Sparkle staging tests. No keychain or release credentials."""
import base64
import hashlib
import importlib.util
import json
import plistlib
import sys
import tempfile
import threading
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path
from unittest.mock import patch

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("appcast", ROOT / "desktop/packaging/Generate-Mac-Appcast.py")
appcast = importlib.util.module_from_spec(spec)
spec.loader.exec_module(appcast)
NS = appcast.NS
PREFIX = "https://github.com/blowingwind05/Aurora/releases/download/v0.8.1/"
CERT = "A" * 40


class AppcastTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.signer = Ed25519PrivateKey.generate()
        self.key = base64.b64encode(self.signer.public_key().public_bytes_raw()).decode()
        self.here = self.root / "packaging"
        self.here.mkdir()
        (self.here / "Info.plist").write_bytes(plistlib.dumps({"SUPublicEDKey": self.key}))

    def generate(self, command, **kwargs):
        if command[0] == "/usr/bin/curl":
            self.assertNotIn("input", kwargs)
            self.assertTrue(command[-1].startswith(appcast.RELEASE))
            version = command[-1].split("/")[-2][1:]
            if self.barrier:
                self.barrier.wait(timeout=5)
            command[-2].write_bytes(version.encode())
            if version == self.unavailable:
                raise appcast.subprocess.CalledProcessError(22, command)
            return
        if command[0] == "/bin/bash":
            return
        self.assertEqual(command[0].name, "generate_appcast")
        self.assertEqual(kwargs["input"], "fixture\n")
        self.assertNotIn("fixture", command)
        source = command[-1]
        feed = command[command.index("-o") + 1]
        self.assertEqual(command[command.index("--download-url-prefix") + 1], PREFIX)
        root = ET.fromstring("<rss><channel><item/></channel></rss>")
        item = root.find("./channel/item")
        ET.SubElement(item, NS + "version").text = "0.8.1"

        def enclosure(parent, path):
            data = path.read_bytes()
            element = ET.SubElement(parent, "enclosure", url=PREFIX + path.name, length=str(len(data)))
            element.set(NS + "edSignature", base64.b64encode(self.signer.sign(data)).decode())
            return element

        enclosure(item, next(source.glob("Aurora-*.dmg")))
        versions = sorted((p.stem.removeprefix("previous-") for p in source.glob("previous-*.dmg")), reverse=True)
        if list(source.glob("previous.*")):
            versions.append("0.8.0")
        self.assertEqual(command[command.index("--maximum-deltas") + 1], str(max(1, len(versions))))
        if versions:
            group = ET.SubElement(item, NS + "deltas")
            for version in versions:
                delta = source / f"Aurora081-{version}.delta"
                delta.write_bytes(version.encode())
                enclosure(group, delta).set(NS + "deltaFrom", version)
        ET.ElementTree(root).write(feed)

    def stage(self, arch, base=None, version="0.8.1", previous="0.8.0", manifest=None,
              parallel=False, unavailable=None, wrong_version=None):
        self.barrier = threading.Barrier(3) if parallel else None
        self.unavailable = unavailable
        dmg = self.root / f"{arch}.dmg"
        dmg.write_bytes(arch.encode())
        output = self.root / arch
        argv = ["generate", arch, str(dmg), PREFIX, str(output)]
        if manifest:
            argv.extend(["--baselines", str(manifest)])
        if base:
            old = self.root / base
            old.write_bytes(b"old")
            argv.extend(["--previous", str(old), "--previous-version", previous])
        env = {"AURORA_MAC_SIGNING_CERT_SHA1": CERT, "AURORA_SPARKLE_PRIVATE_KEY": "fixture",
               "AURORA_SPARKLE_NOTES": "A & B <1>"}
        def inspect(path, directory, architecture, cert, key):
            self.assertEqual((architecture, cert, key), (arch, CERT, self.key))
            if path.name.startswith("Aurora-"):
                return version
            if path.stem == "previous":
                return "0.8.0"
            actual = path.read_text()
            return "0.7.1" if actual == wrong_version else actual

        with (patch.object(appcast, "HERE", self.here), patch.object(appcast, "os", environ=env),
              patch.object(sys, "argv", argv), patch.object(appcast.subprocess, "run", self.generate),
              patch.object(appcast, "inspect_archive", side_effect=inspect)):
            appcast.main()
        return output

    def release(self, version):
        name = f"Aurora-{version}-macOS-arm64.dmg"
        asset = dict(name=name, size=len(version), digest="sha256:" + hashlib.sha256(version.encode()).hexdigest(),
                     browser_download_url=appcast.RELEASE + f"v{version}/" + name)
        return dict(tag_name="v" + version, draft=False, prerelease=False, assets=[asset])

    def manifest(self, **fields):
        fields.setdefault("releases", [self.release(v) for v in ("0.8.0", "0.7.9", "0.7.8", "0.7.7")])
        path = self.root / "baselines.json"
        path.write_text(json.dumps(fields))
        return path

    def test_transition(self):
        for flag in [None, "true", 1, False]:
            path = self.manifest(**({} if flag is None else {"mac_multi_delta_ready": flag}))
            self.assertEqual([c[0] for c in appcast.baseline_candidates(path, "arm64", "0.8.1")], ["0.8.0"])
        output = self.stage("arm64", manifest=path)
        self.assertEqual([p.name for p in output.glob("*.delta")], ["Aurora-0.8.0-to-0.8.1-macOS-arm64.delta"])

    def test_three_direct_deltas(self):
        output = self.stage("arm64", manifest=self.manifest(mac_multi_delta_ready=True), parallel=True)
        feed = output / "macos-arm64.xml"
        versions = ["0.8.0", "0.7.9", "0.7.8"]
        full = "Aurora-0.8.1-macOS-arm64.dmg"
        args = (feed, output, PREFIX, self.key, full, "0.8.1", versions)
        files = appcast.verify_feed(*args)
        self.assertEqual(set(output.iterdir()), {feed, *files})
        self.assertEqual([p.name for p in files[1:]], [f"Aurora-{v}-to-0.8.1-macOS-arm64.delta" for v in versions])
        for path in files[1:]:
            original = path.read_bytes()
            path.write_bytes(b"x" * len(original))
            with self.assertRaises(InvalidSignature):
                appcast.verify_feed(*args)
            path.write_bytes(original)
        original = feed.read_bytes()
        for field, value in [(NS + "deltaFrom", "0.8.0"), (NS + "deltaFrom", "0.7.7"),
                             ("url", PREFIX + "../bad.delta"), ("url", PREFIX + files[1].name)]:
            tree = ET.ElementTree(ET.fromstring(original))
            tree.findall("./channel/item/" + NS + "deltas/enclosure")[-1].set(field, value)
            tree.write(feed)
            with self.assertRaises(ValueError):
                appcast.verify_feed(*args)

    def test_isolated_failures(self):
        releases = [self.release(v) for v in ("0.8.0", "0.7.9", "0.7.8")]
        releases[0]["assets"][0]["digest"] = "sha256:" + "0" * 64
        output = self.stage("arm64", manifest=self.manifest(releases=releases, mac_multi_delta_ready=True),
                            unavailable="0.7.9")
        self.assertEqual([p.name for p in output.glob("*.delta")], ["Aurora-0.7.8-to-0.8.1-macOS-arm64.delta"])
        self.assertFalse(list((self.root / "obj").iterdir()))

    def test_mismatched_signed_base_and_missing_manifest(self):
        output = self.stage("arm64", manifest=self.manifest(), wrong_version="0.8.0")
        self.assertEqual(len(list(output.iterdir())), 2)
        output = self.stage("x64", manifest=self.root / "missing.json")
        self.assertEqual(len(list(output.iterdir())), 2)

    def test_untrusted_metadata(self):
        release = self.release("0.8.0")
        asset, = release["assets"]
        for invalid in [release | {"draft": True}, release | {"prerelease": True},
                        self.release("0.8.1"), self.release("0.9.0"), release | {"assets": [asset, asset]},
                        release | {"assets": []}, release | {"assets": [asset | {"size": True}]},
                        release | {"assets": [asset | {"digest": None}]},
                        release | {"assets": [asset | {"browser_download_url": "https://example.org/a.dmg"}]}]:
            path = self.manifest(releases=[invalid, self.release("0.7.9")], mac_multi_delta_ready=True)
            self.assertEqual([c[0] for c in appcast.baseline_candidates(path, "arm64", "0.8.1")], ["0.7.9"])
        path = self.manifest(releases=[release, release, self.release("0.7.9")], mac_multi_delta_ready=True)
        self.assertEqual([c[0] for c in appcast.baseline_candidates(path, "arm64", "0.8.1")], ["0.8.0", "0.7.9"])

    def test_modes_are_exclusive(self):
        with patch.object(sys, "stderr"), self.assertRaises(SystemExit):
            self.stage("arm64", base="old.dmg", manifest=self.manifest())
        self.assertFalse((self.root / "arm64").exists())

    def test_release_public_key(self):
        info = plistlib.loads((appcast.HERE / "Info.plist").read_bytes())
        self.assertEqual(info["SUPublicEDKey"], "raoiR4yuY2+mu+AJbIn0m2FYg74wZhrooGcdtZy8ZuA=")

    def test_wrong_base_version(self):
        with patch.object(sys, "stderr"), self.assertRaises(SystemExit):
            self.stage("x64", "old.dmg", previous="0.7.9")
        self.assertFalse((self.root / "x64").exists())

    def test_shared_release(self):
        names = set()
        for arch, base in [("arm64", "arm.dmg"), ("x64", "intel.zip")]:
            output = self.stage(arch, base)
            feed = output / f"macos-{arch}.xml"
            full = f"Aurora-0.8.1-macOS-{arch}.dmg"
            delta = f"Aurora-0.8.0-to-0.8.1-macOS-{arch}.delta"
            self.assertEqual((output / full).read_bytes(), arch.encode())
            self.assertEqual(ET.parse(feed).findtext("./channel/item/description"), "A & B <1>")
            self.assertEqual(appcast.verify_feed(feed, output, PREFIX, self.key, full, "0.8.1", "0.8.0"),
                             [output / full, output / delta])
            files = {p.name for p in output.iterdir()}
            self.assertFalse(names & files)
            names.update(files)

    def test_full_only_and_tampering(self):
        output = self.stage("x64")
        self.assertEqual(len(list(output.iterdir())), 2)
        dmg = next(output.glob("*.dmg"))
        args = (output / "macos-x64.xml", output, PREFIX, self.key, dmg.name, "0.8.1", None)
        dmg.write_bytes(b"bad")
        with self.assertRaises(InvalidSignature):
            appcast.verify_feed(*args)
        dmg.write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "size"):
            appcast.verify_feed(*args)

    def test_reject_mislabeled_release(self):
        for prefix in [PREFIX + "{arch}/", PREFIX.rstrip("/"), PREFIX.replace("https:", "http:"),
                       PREFIX.replace("Aurora", "Other")]:
            with self.assertRaises(ValueError):
                appcast.release_version(prefix)
        with patch.object(sys, "stderr"), self.assertRaises(SystemExit):
            self.stage("arm64", version="0.8.0")
        self.assertFalse((self.root / "arm64").exists())

    def test_pinned_image_and_app_detach_on_wrong_arch(self):
        mount = self.root / "mounted"
        with (patch.object(appcast.subprocess, "run") as run,
              patch.object(appcast.subprocess, "check_output", return_value="x86_64"),
              patch.object(appcast.plistlib, "loads", return_value={}),
              patch.object(Path, "read_bytes", return_value=b""), self.assertRaises(ValueError)):
            appcast.inspect_archive(Path("test.dmg"), mount, "arm64", CERT, self.key)
        commands = [call.args[0] for call in run.call_args_list]
        self.assertIn(CERT, commands[0][-2])
        self.assertIn(".disk-image", commands[0][-2])
        self.assertIn("-readonly", commands[1])
        self.assertIn(CERT, commands[-2][-2])
        self.assertEqual(commands[-1], ["/usr/bin/hdiutil", "detach", mount])


if __name__ == "__main__":
    unittest.main()
