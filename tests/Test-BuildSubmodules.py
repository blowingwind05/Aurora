#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the build cache using only temporary, local Git repositories."""

from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True).strip()


class BuildCache(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="engine cache ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.upstream = self.root / "upstream"
        self.upstream.mkdir()
        git(self.upstream, "init", "-q")
        self.engine = self.root / "engine"
        self.engine.mkdir()
        self.script = self.engine / "Initialize-BuildSubmodules.py"
        shutil.copyfile(Path(__file__).resolve().parents[1] / "engine" / self.script.name, self.script)
        self.cache = self.root / ".local/cache/engine/moonlight/lib.git"
        self.first = self.commit("first")
        self.second = self.commit("second")
        self.pin(self.first)

    def commit(self, value):
        (self.upstream / "data").write_text(value)
        git(self.upstream, "add", "data")
        git(self.upstream, "-c", "user.name=test", "-c", "user.email=test@example.org",
            "-c", "commit.gpgsign=false", "commit", "-qm", value)
        return git(self.upstream, "rev-parse", "HEAD")

    def pin(self, revision):
        self.revision = revision
        pin = {"repository": self.upstream.as_uri(), "revision": revision}
        (self.engine / "EngineSources.json").write_text(json.dumps(
            {"moonlight": {"dependencies": {"vendor/lib": pin}}}))

    def build(self, name, *, expect_failure=False):
        source = self.root / name
        result = subprocess.run([sys.executable, self.script, "moonlight", "windows", source],
                                capture_output=True, text=True, timeout=30)
        if expect_failure:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(self.revision, result.stderr)
            return
        self.assertEqual(result.returncode, 0, result.stderr)
        repo = source / "vendor/lib"
        self.assertEqual(git(repo, "rev-parse", "HEAD"), self.revision)
        self.assertEqual(git(repo, "remote", "get-url", "origin"), self.upstream.as_uri())

    def test_concurrent_cold_start_and_offline(self):
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(self.build, ["one", "two"]))
        self.assertEqual(list(self.cache.parent.glob("*.git")), [self.cache])
        self.assertEqual(git(self.cache, "rev-parse", "--is-bare-repository"), "true")
        self.assertEqual(git(self.cache, "rev-list", "--all"), self.first)
        self.pin(self.second)
        self.build("updated")
        updated, = self.cache.parent.glob(f"lib-{self.second}-*.git")
        self.assertEqual(git(updated, "rev-list", "--all"), self.second)
        self.assertEqual(git(self.cache, "rev-list", "--all"), self.first)
        self.upstream.rename(self.root / "offline")
        self.build("warm")
        self.pin(self.first)
        self.build("rollback")

    def test_damaged_mirror(self):
        self.build("initial")
        blob = git(self.cache, "rev-parse", self.first + ":data")
        (self.cache / "objects" / blob[:2] / blob[2:]).rename(self.root / "lost-blob")
        self.build("recover")
        self.assertEqual(git(self.cache, "rev-parse", "refs/heads/pinned"), self.first)
        self.upstream.rename(self.root / "offline")
        self.build("reuse")

    def test_unknown_pin_is_not_published(self):
        for revision in ("main", "a" * 40):
            self.pin(revision)
            self.build(revision, expect_failure=True)
            self.assertFalse(list(self.cache.parent.glob("*.git")))


if __name__ == "__main__":
    unittest.main()
