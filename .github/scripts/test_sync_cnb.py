import hashlib
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch
from urllib.error import HTTPError

from sync_cnb import Mirror, prepare, release_body
import json


class SyncTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        file = Path(tmp.name) / "app.apk"
        file.write_bytes(b"abc")
        digest = hashlib.sha256(b"abc").hexdigest()
        self.files = {file.name: (file, digest)}
        self.source = dict(tag_name="v1.2.3", name="test", body="")
        self.asset = dict(name=file.name, size=3, hash_algo="SHA-256", hash_value=digest)
        self.target = dict(self.source, id="42", draft=True, prerelease=False, assets=[])
        self.mirror = Mirror("example/aurora", "test")
        self.mirror.upload = Mock()
        self.mirror.api = Mock()

    def sync(self, *responses):
        self.mirror.api.side_effect = list(responses)
        self.mirror.sync(self.source, self.files)

    def test_create_and_publish(self):
        self.sync(HTTPError("", 404, "", None, None), self.target,
                  dict(self.target, assets=[self.asset]), None, self.source)
        self.mirror.upload.assert_called_once()
        self.assertTrue(self.mirror.api.call_args_list[1].args[1]["draft"])
        self.assertEqual(self.mirror.api.call_args_list[-2].args[-1], "PATCH")

    def test_resume(self):
        partial = dict(self.target, assets=[self.asset])
        self.sync(partial, partial, None, self.source)
        self.mirror.upload.assert_not_called()

    def test_repeated_publish(self):
        self.sync(dict(self.target, draft=False, assets=[self.asset]), self.source)
        self.assertEqual(self.mirror.api.call_count, 2)
        self.mirror.upload.assert_not_called()

    def test_append_late_feed(self):
        target = dict(self.target, draft=False, assets=[self.asset])
        feed = self.files["app.apk"][0].with_name("latest.json")
        feed.write_bytes(b"abc")
        self.files[feed.name] = (feed, self.files["app.apk"][1])
        self.sync(target, dict(target, assets=[self.asset, dict(self.asset, name=feed.name)]), self.source)
        self.mirror.upload.assert_called_once_with("/42", feed)

    def test_edited_notes(self):
        self.sync(dict(self.target, draft=False, assets=[self.asset], body="old"), None, self.source, self.source)
        self.assertEqual(self.mirror.api.call_args_list[1].args, ("/42", {"name": "test", "body": ""}, "PATCH"))
        self.mirror.upload.assert_not_called()

    def test_download_table_mirror_and_edit(self):
        tag = self.source["tag_name"]
        gh = "https://github.com/example/aurora/releases/download/"
        app = "Aurora-Android-1.2.3.apk"
        path, digest = self.files["app.apk"]
        self.files[app] = path, digest
        notes = "## 修复\n\n[原始文档](" + gh + "v1.2.3/README)"
        self.source["body"] = release_body(tag, self.files, notes, gh).replace("\n", "\r\n")
        final = release_body(tag, self.files, self.source["body"], self.mirror.public)
        self.assertEqual(final.count("## 下载安装"), 1)
        self.assertEqual(final.count("下载 APK"), 1)
        self.assertIn("(https://cnb.cool/example/aurora/-/releases/download/v1.2.3/" + app + ")", final)
        self.assertNotIn(gh + tag + "/" + app, final)
        self.assertTrue(final.endswith(notes))
        self.assertNotIn("Windows", final)
        target = dict(self.target, draft=False, assets=[self.asset, dict(self.asset, name=app)])
        patched = dict(target, body=final)
        self.mirror.api.side_effect = [target, None, patched, patched]
        self.mirror.sync(self.source, self.files, allow_publish=False)
        self.mirror.sync(self.source, self.files, allow_publish=False)
        self.assertEqual(self.mirror.api.call_args_list[1].args,
                         ("/42", {"name": "test", "body": final}, "PATCH"))
        self.assertEqual(self.mirror.api.call_count, 4)
        self.mirror.upload.assert_not_called()

    def test_incomplete_feeds_never_advance(self):
        self.mirror.publish_feeds("v1.2.3", self.files)
        self.mirror.api.assert_not_called()

    def test_withdraw_exact_release_only(self):
        self.mirror.api.side_effect = [dict(self.target, draft=False), None]
        self.mirror.withdraw("v1.2.3")
        self.mirror.api.assert_called_with("/42", method="DELETE")

    def test_withdraw_mismatch(self):
        self.mirror.api.return_value = dict(self.target, draft=False)
        with self.assertRaises(ValueError):
            self.mirror.withdraw("v1.2.4")
        self.mirror.api.assert_called_once()

    def test_rollback_does_not_promote_release(self):
        self.mirror.api.return_value = dict(self.target, draft=False, assets=[self.asset])
        self.mirror.sync(self.source, self.files, latest=False)
        self.mirror.api.assert_called_once_with("/tags/v1.2.3")

    def test_edit_never_creates_or_promotes(self):
        self.mirror.api.side_effect = [HTTPError("", 404, "", None, None), self.target]
        for error in (HTTPError, ValueError):
            with self.assertRaises(error):
                self.mirror.sync(self.source, self.files, allow_publish=False)
        self.assertEqual(self.mirror.api.call_count, 2)
        self.mirror.upload.assert_not_called()

    def test_guard_before_publication(self):
        self.mirror.guard = Mock(side_effect=[None, ValueError("withdrawn")])
        with self.assertRaisesRegex(ValueError, "withdrawn"):
            self.sync(self.target, dict(self.target, assets=[self.asset]))
        self.assertEqual(self.mirror.api.call_count, 2)

    def test_conflict(self):
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            self.sync(dict(self.target, assets=[dict(self.asset, hash_value="bad")]))
        self.mirror.upload.assert_not_called()

    def test_incomplete(self):
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            self.sync(self.target, self.target)
        self.assertEqual(self.mirror.api.call_count, 2)

    @patch("sync_cnb.urlopen")
    def test_public_download(self, request):
        response = request.return_value.__enter__.return_value
        response.url = "https://cdn.example/app.apk"
        response.status = 206
        response.getheader.return_value = "bytes 0-2/3"
        response.read.return_value = b"abc"
        self.mirror.check_public("v1.2.3", self.files)
        self.assertFalse(request.call_args.args[0].has_header("Authorization"))
        response.read.return_value = b"xyz"
        with self.assertRaisesRegex(ValueError, "Public download mismatch"):
            self.mirror.check_public("v1.2.3", self.files)

    def test_mirror_feeds(self):
        folder = self.files["app.apk"][0].parent
        updates = folder / "updates"
        updates.mkdir()
        prefix = "https://github.com/org/app/releases/download/v1.2.3/"
        name = "Aurora-test.dmg"
        (folder / name).write_bytes(b"abc")
        item = dict(name=name, browser_download_url=prefix + name, size=3,
                    digest="sha256:" + self.asset["hash_value"], state="uploaded")
        release = dict(self.source, draft=False, prerelease=False, assets=[item])
        (updates / "latest.json").write_text(json.dumps(release))
        xml = ('<rss xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">'
               '<channel><item><sparkle:version>1.2.3</sparkle:version>'
               f'<enclosure url="{prefix}{name}" length="3" sparkle:edSignature="signature"/>'
               '</item></channel></rss>')
        for arch in ("arm64", "x64"):
            (updates / f"macos-{arch}.xml").write_text(xml)
        files = prepare(release, updates, folder, "org/app", folder, "group/repo")
        url = "https://cnb.cool/group/repo/-/releases/download/v1.2.3/" + name
        self.assertEqual(json.loads(files["latest.json"][0].read_bytes())["assets"][0]["browser_download_url"], url)
        for arch in ("arm64", "x64"):
            self.assertEqual(files[f"macos-{arch}.xml"][0].read_text(), xml.replace(prefix + name, url))
        (folder / name).write_bytes(b"bad")
        with self.assertRaisesRegex(ValueError, "GitHub digest mismatch"):
            prepare(release, updates, folder, "org/app", folder, "group/repo")

    @patch("sync_cnb.urlopen")
    def test_signed_put_has_no_token(self, request):
        mirror = Mirror("example/aurora", "test")
        confirm = "/42/asset-upload-confirmation/token/app.apk"
        mirror.api = Mock(return_value=dict(upload_url="https://storage.example/file",
                                            verify_url=mirror.base + confirm))
        mirror.upload("/42", self.files["app.apk"][0])
        upload = request.call_args.args[0]
        self.assertEqual(upload.method, "PUT")
        self.assertFalse(upload.has_header("Authorization"))
        mirror.api.assert_called_with(confirm, method="POST")


if __name__ == "__main__":
    unittest.main()
