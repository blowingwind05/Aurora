# SPDX-License-Identifier: GPL-3.0-only
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from threading import Barrier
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

    def window(self, releases):
        index = self.metadata.with_name("baselines.json")
        index.write_text(json.dumps({"releases": releases}), encoding="utf-8")
        with patch.object(android, "MANIFEST", self.metadata):
            android.stage(self.target, self.output, Path("."))

    def test_empty_index_does_not_fall_back(self):
        with patch.object(android, "inspect_apk", return_value=self.new), patch.object(android, "fetch") as fetch:
            self.window([])
            fetch.assert_not_called()
        self.assertEqual([p.name for p in self.output.iterdir()], ["Aurora-Android-0.8.3.apk"])

    def test_invalid_window_is_not_latest(self):
        with patch.object(android, "inspect_apk", return_value=self.new), patch.object(android, "fetch") as fetch:
            for invalid in [None, {}, [self.release] * 4]:
                with self.assertRaises(ValueError):
                    self.window(invalid)
                self.assertFalse(self.output.exists())
            fetch.assert_not_called()

    def test_bad_entry_and_same_version_are_skipped(self):
        with patch.object(android, "inspect_apk", return_value=self.old), patch.object(android, "fetch") as fetch:
            self.window([{}, self.release])
            fetch.assert_not_called()
        self.assertEqual([p.name for p in self.output.iterdir()], [self.base.name])

    @unittest.skipUnless(shutil.which("zstd"), "zstd required for round trip")
    def test_three_parallel_downloads_direct_patches_and_isolated_failures(self):
        releases = [json.loads(json.dumps(self.release).replace("0.8.2", version))
                    for version in ("0.8.4", "0.8.3", "0.8.2")]
        target = ("0.8.5", 805, self.new[2])

        def download(url, dest, limit):
            ready.wait(timeout=5)
            if fail and "0.8.4" in url:
                raise subprocess.CalledProcessError(1, "curl")
            shutil.copyfile(self.base, dest)

        def inspect(apk, tools):
            if apk.name == "signed.apk":
                return target
            version = apk.stem.split("-")[-1]
            signer = "b" * 64 if fail and version == "0.8.3" else target[2]
            return version, int(version.replace(".", "")), signer

        for fail in (False, True):
            ready = Barrier(3)
            self.output = self.base.parent / str(fail) / "release"
            with patch.object(android, "fetch", side_effect=download), \
                    patch.object(android, "inspect_apk", side_effect=inspect):
                self.window(releases)
            expected = {"Aurora-Android-0.8.5.apk"}
            for v in ([2] if fail else [2, 3, 4]):
                expected.add(f"Aurora-Android-0.8.{v}-to-0.8.5.apk.zst")
            self.assertEqual({p.name for p in self.output.iterdir()}, expected)
            self.assertEqual(list(self.output.parent.iterdir()), [self.output])

    def test_large_delta_keeps_only_full_apk(self):
        def oversized(base, signed, delta, restored):
            shutil.copyfile(signed, delta)
        with patch.object(android, "inspect_apk", side_effect=[self.new, self.old]), \
                patch.object(android, "make_patch", side_effect=oversized):
            self.offline()
        self.assertEqual([p.suffix for p in self.output.iterdir()], [".apk"])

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
            with patch.object(android, "inspect_apk", side_effect=[new, old]), self.assertRaises(ValueError):
                self.offline()
            self.assertFalse(self.output.exists())

    def test_invalid_signature_stops_staging(self):
        with patch.object(android, "inspect_apk", side_effect=subprocess.CalledProcessError(1, "verify")):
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

        with patch.object(android, "inspect_apk", side_effect=[self.new, self.old]), \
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
                patch.object(android, "inspect_apk", side_effect=[self.new, self.old]):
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
