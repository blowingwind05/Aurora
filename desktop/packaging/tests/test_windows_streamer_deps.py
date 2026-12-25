# SPDX-License-Identifier: GPL-3.0-only
"""Offline checks for the Windows Moonlight download cache."""

import hashlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import WindowsStreamerDeps as deps
sys.path.pop(0)


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as archive:
            archive.writestr("sample", b"codec")
        self.data = buffer.getvalue()
        sha = hashlib.sha256(self.data).hexdigest()
        self.cache = self.root / "cache"
        self.target = self.cache / f"{sha}.zip"
        self.addCleanup(patch.stopall)
        patch.dict(os.environ, {"AURORA_MOONLIGHT_DEPS_ARCHIVE": ""}).start()
        patch.multiple(deps, CACHE=self.cache, SHA256=sha).start()
        self.download = patch.object(deps.urllib.request, "urlopen",
                                     return_value=io.BytesIO(self.data)).start()

    def read_archive(self):
        with deps.archive() as archive:
            self.assertEqual(archive.read("sample"), b"codec")

    def test_download_then_offline_hit(self):
        self.read_archive()
        self.assertEqual(self.target.read_bytes(), self.data)
        self.read_archive()
        self.download.assert_called_once_with(deps.URL, timeout=120)

    def test_corrupt_cache_is_replaced(self):
        self.cache.mkdir()
        self.target.write_bytes(b"truncated")
        self.read_archive()
        self.assertEqual(self.target.read_bytes(), self.data)
        self.download.assert_called_once()

    def test_changed_pin_keeps_previous_archive(self):
        self.cache.mkdir()
        previous = self.cache / f"{hashlib.sha256(b'old').hexdigest()}.zip"
        previous.write_bytes(b"old")
        self.read_archive()
        self.assertEqual(previous.read_bytes(), b"old")
        self.assertEqual(self.target.read_bytes(), self.data)

    def test_bad_download_is_never_published(self):
        self.download.return_value = io.BytesIO(b"wrong")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            deps.archive()
        self.assertFalse(self.target.exists())

    def test_failed_replace_preserves_original_and_cleans_temporary(self):
        self.cache.mkdir()
        self.target.write_bytes(b"old")
        with patch.object(Path, "replace", side_effect=PermissionError), self.assertRaises(PermissionError):
            deps.archive()
        self.assertEqual(list(self.cache.iterdir()), [self.target])
        self.assertEqual(self.target.read_bytes(), b"old")

    def test_explicit_file_is_required_and_checked_even_on_cache_hit(self):
        self.cache.mkdir()
        self.target.write_bytes(self.data)
        local = self.root / "explicit.zip"
        os.environ["AURORA_MOONLIGHT_DEPS_ARCHIVE"] = str(local)
        with self.assertRaises(FileNotFoundError):
            deps.archive()
        local.write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            deps.archive()
        self.target.unlink()
        local.write_bytes(self.data)
        self.read_archive()
        self.assertFalse(self.target.exists())
        self.download.assert_not_called()


if __name__ == "__main__":
    unittest.main()
