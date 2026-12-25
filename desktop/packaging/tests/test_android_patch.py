# SPDX-License-Identifier: GPL-3.0-only
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

script = Path(__file__).resolve().parents[1] / "New-AndroidPatch.py"
spec = importlib.util.spec_from_file_location("android_patch", script)
android = importlib.util.module_from_spec(spec)
spec.loader.exec_module(android)


class AndroidPatchTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        self.output = root / "artifacts"
        self.base = root / "Aurora-Android-0.8.2.apk"
        self.base.write_bytes(bytes(range(256)) * 1024)
        self.target = root / "app-debug.apk"
        self.target.write_bytes(b"new" + self.base.read_bytes() + b"signed")
        self.asset = dict(name=self.base.name, state="uploaded", size=self.base.stat().st_size,
                          digest="sha256:" + android.sha256(self.base),
                          browser_download_url=android.DOWNLOAD + "v0.8.2/" + self.base.name)
        self.release = dict(tag_name="v0.8.2", draft=False, prerelease=False, assets=[self.asset])
        self.metadata = root / "published.json"
        self.metadata.write_text(json.dumps(self.release), encoding="utf-8")
        self.old = ("0.8.2", 802, "a" * 64)
        self.new = ("0.8.3", 803, "a" * 64)

    def offline(self):
        android.stage(self.target, self.output, Path("."), self.metadata, self.base)

    def test_only_stable_unique_uploaded_asset(self):
        for change in [dict(draft=True), dict(prerelease=True), dict(tag_name="v0.8.2-rc1"),
                       dict(assets=[]), dict(assets=[self.asset, self.asset])]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                android.previous_asset(self.release | change)
        for change in [dict(state="new"), dict(name="app-debug.apk"), dict(size=True), dict(size=0),
                       dict(digest="sha256:bad"), dict(browser_download_url="https://invalid.example/a")]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                android.previous_asset(self.release | dict(assets=[self.asset | change]))

    def test_wrong_base_size_or_digest(self):
        for body in [b"short", b"x" * self.asset["size"]]:
            self.base.write_bytes(body)
            with patch.object(android, "inspect_apk") as inspect, self.assertRaisesRegex(ValueError, "Base APK"):
                self.offline()
            inspect.assert_not_called()
            self.assertFalse(self.output.exists())

    def test_reject_wrong_version_code_or_signer(self):
        for old, new in [(("0.8.1", 801, self.old[2]), self.new), (self.old, self.old),
                         (self.old, ("0.8.3", 802, self.old[2])), (self.old, ("0.8.3", 803, "b" * 64))]:
            with patch.object(android, "inspect_apk", side_effect=[old, new]), self.assertRaises(ValueError):
                self.offline()
            self.assertFalse(self.output.exists())

    def test_invalid_signature_stops_staging(self):
        with patch.object(android, "inspect_apk", side_effect=[self.old, subprocess.CalledProcessError(1, "verify")]):
            with self.assertRaises(subprocess.CalledProcessError):
                self.offline()
        self.assertFalse(self.output.exists())

    def test_wrong_restored_hash_never_published(self):
        def corrupt(command, check):
            self.assertTrue(check)
            path = Path(command[-1])
            if "-d" in command:
                path.write_bytes(b"x" * self.target.stat().st_size)
            else:
                self.assertEqual(command[:3], ["zstd", "-9", "--long=27"])
                self.assertIn(f"--patch-from={self.base}", command)
                path.write_bytes(b"patch")

        with patch.object(android, "inspect_apk", side_effect=[self.old, self.new]), \
                patch.object(subprocess, "run", side_effect=corrupt), \
                self.assertRaisesRegex(ValueError, "Reconstructed"):
            self.offline()
        self.assertFalse(self.output.exists())

    @unittest.skipUnless(shutil.which("zstd"), "zstd required for round trip")
    def test_release_fetch_and_real_round_trip(self):
        def public_fetch(url, dest, limit):
            self.assertEqual(url, self.asset["browser_download_url"])
            source = self.base
            self.assertLessEqual(source.stat().st_size, limit)
            shutil.copyfile(source, dest)

        self.asset.pop("state")
        self.metadata.write_text(json.dumps(self.release), encoding="utf-8")
        with patch.object(android, "MANIFEST", self.metadata), \
                patch.object(android, "fetch", side_effect=public_fetch) as fetch, \
                patch.object(android, "inspect_apk", side_effect=[self.old, self.new]):
            android.stage(self.target, self.output, Path("."))
        self.assertEqual(fetch.call_count, 1)
        delta = self.output / "Aurora-Android-0.8.2-to-0.8.3.apk.zst"
        apk = self.output / "Aurora-Android-0.8.3.apk"
        self.assertEqual(set(self.output.iterdir()), {delta, apk})
        self.assertEqual(apk.read_bytes(), self.target.read_bytes())
        restored = subprocess.check_output(["zstd", "-dc", "--long=27", f"--patch-from={self.base}", delta])
        self.assertEqual(restored, self.target.read_bytes())
        with self.assertRaises(FileExistsError):
            self.offline()


if __name__ == "__main__":
    unittest.main()
