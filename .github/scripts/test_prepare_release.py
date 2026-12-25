import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from urllib.parse import parse_qs, urlsplit

import prepare_release as p


class DraftTests(unittest.TestCase):
    def test_android_verifier_uses_staging_sdk(self):
        import os
        import verify_mobile
        for version in ("36.0.0", "37.0.0"):
            folder = self.root / "build-tools" / version
            (folder / "lib").mkdir(parents=True)
            (folder / "lib/apksigner.jar").touch()
            (folder / ("aapt.exe" if os.name == "nt" else "aapt")).touch()
        apk = self.root / "app.apk"
        with patch.dict(os.environ, ANDROID_HOME=str(self.root)), patch.object(
                verify_mobile.runpy, "run_path") as loader:
            inspect = loader.return_value.__getitem__.return_value
            inspect.return_value = ("0.8.6", 806, "ab" * 32)
            verify_mobile.verify_android(apk, "0.8.6")
            inspect.assert_called_once_with(apk, self.root / "build-tools" / "36.0.0")

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.window = {"releases": [{"tag_name": "v1.0.0"}]}
        self.enterContext(patch.dict(p.export, read_window=lambda path: self.window))
        self.items = {
            "Aurora-Windows-release": ["Aurora-1.0.1-Setup.exe", "Aurora-1.0.0-to-1.0.1-Patch.exe"],
            "Aurora-Android-release": ["Aurora-Android-1.0.1.apk"],
            "Aurora-iOS-arm64-test-unsigned": ["Aurora-iOS-arm64-test-unsigned.ipa"],
            "Aurora-macOS-arm64-sparkle": ["macos-arm64.xml", "Aurora-1.0.1-macOS-arm64.dmg"],
            "Aurora-macOS-x64-sparkle": ["macos-x64.xml", "Aurora-1.0.1-macOS-x64.dmg"],
        }
        for folder, names in self.items.items():
            (self.root / folder).mkdir()
            for name in names:
                file = self.root / folder / name
                file.write_bytes(b"MZ" + name.encode())
                if name.endswith(".exe"):
                    file.with_name(name + ".sha256").write_text(p.sha256(file) + "  " + name)
        self.files = p.collect(self.root, "1.0.1", self.window)
        self.plan = dict(tag_name="v1.0.1", body="Public",
                         assets=[dict(name=name, size=file.stat().st_size, state="uploaded",
                                      digest="sha256:" + p.sha256(file)) for name, file in self.files.items()])
        self.sha = "1" * 40
        self.drafts = []
        self.uploaded = []
        self.interrupt = False
        self.enterContext(patch.object(p, "gh", side_effect=self.request))

    def request(self, path, *args, data=None):
        if path.endswith("/git/ref/heads/main"):
            return {"object": {"sha": self.sha}}
        if path.endswith("/releases?per_page=100"):
            return self.drafts
        if path.endswith("/releases"):
            self.assertIs(data["draft"], True)
            self.assertFalse(self.drafts)
            self.drafts.append(dict(data, id=5, html_url="review", assets=[]))
            return self.drafts[0]
        if path.endswith("/releases/5"):
            return self.drafts[0]
        self.assertTrue(path.startswith("https://uploads.github.com/repos/" + p.REPO + "/releases/5/assets?"))
        name, = parse_qs(urlsplit(path).query)["name"]
        if self.interrupt and len(self.uploaded) == 2:
            raise OSError("interrupt")
        self.assertNotIn(name, self.uploaded)
        self.uploaded.append(name)
        item = next(a for a in self.plan["assets"] if a["name"] == name)
        self.drafts[0]["assets"].append(item.copy())
        return item

    def test_resume_only_missing_assets(self):
        self.interrupt = True
        with self.assertRaises(OSError):
            p.draft(self.root, self.plan, self.sha)
        self.interrupt = False
        for _ in range(2):
            self.assertEqual(p.draft(self.root, self.plan, self.sha), (5, "review"))
        self.assertEqual(len(self.drafts), 1)
        self.assertEqual(set(self.uploaded), set(self.files))
        self.assertTrue(self.drafts[0]["draft"])

    def test_no_overwrite_or_published_changes(self):
        p.draft(self.root, self.plan, self.sha)
        release = self.drafts[0]
        for change in (dict(draft=False), dict(target_commitish="2"*40), dict(body="edited"),
                       dict(assets=[dict(release["assets"][0], digest="bad")])):
            with self.subTest(change=change), patch.dict(release, change), self.assertRaises(ValueError):
                p.draft(self.root, self.plan, self.sha)

    def test_wrong_source(self):
        with self.assertRaises(ValueError):
            p.draft(self.root, self.plan, "3"*40)
        self.assertEqual(self.drafts, [])

    def test_missing_unexpected_or_corrupt_package(self):
        folder = self.root / "Aurora-Windows-release"
        setup = folder / self.items[folder.name][0]
        for name in ["AuroraPrivacySetup.exe", "Aurora-0.1.0-to-1.0.1-Patch.exe", "debug.zip"]:
            (folder / name).write_bytes(b"MZ")
            with self.assertRaises(ValueError):
                p.collect(self.root, "1.0.1", self.window)
            (folder / name).unlink()
        setup.write_bytes(b"MZbad")
        with self.assertRaisesRegex(ValueError, "checksum mismatch"):
            p.collect(self.root, "1.0.1", self.window)
        setup.unlink()
        with self.assertRaisesRegex(ValueError, "Missing packages"):
            p.collect(self.root, "1.0.1", self.window)

    def test_full_downloads_are_scoped_to_tag_and_do_not_change_dialog(self):
        gh = p.export["DOWNLOADS"]
        notes = "第一行\n\n- 第二行"
        with patch("verify_mobile.verify_android"), patch("verify_mobile.verify_ios"), \
                patch("release_updates.generate") as generate, patch.object(p, "FEEDS", ["latest.json"]), \
                patch.dict(p.os.environ, GITHUB_SHA=self.sha):
            # These fixtures are not Sparkle archives. Only check release text here.
            with patch.object(p, "collect", return_value={k: v for k, v in self.files.items()
                                                          if not k.endswith(".dmg")}):
                partial = p.verify(self.root, "1.0.1", notes, "客户端文案")
        self.assertTrue(partial["body"].startswith("## 下载安装"))
        self.assertEqual(generate.call_args.args[2], "客户端文案")
        files = set(self.files) | {"Aurora-1.0.0-to-1.0.1-Patch.exe", "Aurora-Android-1.0.0-to-1.0.1.apk.zst",
                                   "Aurora-1.0.0-to-1.0.1-macOS-x64.delta", "Aurora-Android-1.0.0.apk"}
        body = p.release_body("v1.0.1", files, notes, gh)
        self.assertEqual(body.count(gh), 5)
        for name in ("Aurora-1.0.1-Setup.exe", "Aurora-Android-1.0.1.apk", "Aurora-iOS-arm64-test-unsigned.ipa",
                     "Aurora-1.0.1-macOS-arm64.dmg", "Aurora-1.0.1-macOS-x64.dmg"):
            self.assertIn(f"({gh}v1.0.1/{name})", body)
        self.assertTrue(body.endswith("## 更新内容\n\n" + notes))
        self.assertEqual(body, p.release_body("v1.0.1", files, body, gh))

    def test_release_and_dialog_text(self):
        text = p.description("**Public**", r"line 1\nline 2")
        self.assertEqual(text, ("**Public**", "line 1\nline 2"))
        for notes in [" ", "\x00"]:
            with self.assertRaises(ValueError):
                p.description("Public", notes)


if __name__ == "__main__":
    unittest.main()
