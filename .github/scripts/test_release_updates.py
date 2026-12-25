import base64
import hashlib
import io
import zipfile
import json
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path
from unittest.mock import patch

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

import release_updates as r


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.updates = self.root / "updates"
        self.updates.mkdir()
        self.current("v1.0.0")
        self.tag = "v1.1.0"
        self.release = dict(id=42, tag_name=self.tag, published_at="2026-01-02T00:00:00Z",
                            name="Test", draft=False, prerelease=False, assets=[],
                            body="Public")
        self.event = dict(action="published", release=self.release.copy())
        self.key = Ed25519PrivateKey.generate()
        self.data = {}
        self.asset("Aurora-1.1.0-Setup.exe")
        self.asset("Aurora-Android-1.1.0.apk")
        for arch in ("arm64", "x64"):
            full = self.enclosure(f"Aurora-1.1.0-macOS-{arch}.dmg")
            delta = self.enclosure(f"Aurora-1.0.0-to-1.1.0-macOS-{arch}.delta",
                                   'sparkle:deltaFrom="1.0.0"')
            xml = f"""<rss xmlns:sparkle="{r.NS[1:-1]}"><channel><item>
                <sparkle:version>1.1.0</sparkle:version>
                <sparkle:shortVersionString>1.1.0</sparkle:shortVersionString>
                <sparkle:minimumSystemVersion>12.0</sparkle:minimumSystemVersion>
                <sparkle:hardwareRequirements>{arch}</sparkle:hardwareRequirements>
                {full}<sparkle:deltas>{delta}</sparkle:deltas>
                <description>old</description></item></channel></rss>"""
            if arch == "x64":
                xml = xml.replace("<sparkle:hardwareRequirements>x64</sparkle:hardwareRequirements>", "")
            self.asset(f"macos-{arch}.xml", xml.encode())
        self.enterContext(patch.object(r, "ROOT", self.root))
        self.enterContext(patch.object(r, "Ed25519PublicKey")).from_public_bytes.return_value = self.key.public_key()
        for mod in ("release_updates", "sync_cnb"):
            self.enterContext(patch(mod + ".urlopen", side_effect=lambda url, **kw: io.BytesIO(self.data[url])))
        self.api = self.enterContext(patch.object(r, "api", side_effect=self.request))
        self.mirror = self.enterContext(patch.object(r, "Mirror")).return_value
        self.head = "old"
        self.date = "2026-01-01T00:00:00Z"
        self.writes = []
        self.pending = self.enterContext(patch.object(r, "pending_feeds", side_effect=self.build_pending))

    def build_pending(self, release, folder):
        packages = {}
        for asset in release["assets"]:
            path = self.root / asset["name"]
            path.write_bytes(self.data[asset["browser_download_url"]])
            packages[path.name] = path
        r.generate(release, json.loads((self.updates / "latest.json").read_bytes()),
                   "A & B\n第二行", packages, folder)

    def current(self, tag):
        (self.updates / "latest.json").write_text(json.dumps({"tag_name": tag, "assets": []}))

    def asset(self, name, data=None):
        url = r.export["DOWNLOADS"] + self.tag + "/" + name
        self.data[url] = data = data or name.encode()
        self.release["assets"].append(dict(name=name, id=len(self.data), state="uploaded",
                                          browser_download_url=url, size=len(data),
                                          digest="sha256:" + hashlib.sha256(data).hexdigest()))
        return url

    def enclosure(self, name, extra=""):
        url = self.asset(name)
        sig = base64.b64encode(self.key.sign(self.data[url])).decode()
        return f'<enclosure url="{url}" length="{len(name)}" {extra} sparkle:edSignature="{sig}"/>'

    def request(self, path, payload=None):
        if path.startswith("releases/"):
            return self.release
        if path.startswith("commits?"):
            return [{"commit": {"committer": {"date": self.date}}}]
        if path == "git/ref/heads/main":
            return {"object": {"sha": self.head}}
        if path == "graphql":
            change = payload["variables"]["input"]
            self.assertEqual(change["expectedHeadOid"], self.head)
            self.assertEqual(change["branch"]["branchName"], "main")
            self.writes.append({a["path"]: base64.b64decode(a["contents"])
                                for a in change["fileChanges"]["additions"]})
            self.head = "new"
            return {"data": {"createCommitOnBranch": {"commit": {"oid": self.head}}}}
        self.fail(path)

    def reconcile(self, repo="group/repo", dry=False, kind="release"):
        with tempfile.TemporaryDirectory() as folder, patch.dict(r.os.environ, CNB_TOKEN="fake"):
            r.run(self.event, kind, self.head, Path(folder), repo, dry)

    def test_atomic_and_repeat(self):
        self.reconcile()
        change, = self.writes
        self.assertEqual(set(change), {"updates/" + f for f in r.OUTPUTS})
        self.assertEqual(json.loads(change["updates/latest.json"])["body"], "A & B\n第二行")
        for name in r.FEEDS[1:]:
            item = ET.fromstring(change["updates/" + name]).find("channel/item")
            self.assertEqual(item.findtext("description"), "A & B\n第二行")
            self.assertEqual(len(list(item.iter("enclosure"))), 2)
        self.assertEqual(self.mirror.sync.call_args.args[0]["body"], "Public")
        self.mirror.publish_feeds.assert_called_once()
        for path, data in change.items():
            (self.root / path).write_bytes(data)
        self.reconcile()
        self.assertEqual(len(self.writes), 1)
        self.event["action"] = "edited"
        self.release["body"] = "Edited public Markdown"
        self.mirror.reset_mock()
        self.reconcile()
        self.mirror.publish_feeds.assert_not_called()
        self.mirror.check_public.assert_not_called()
        self.assertEqual(len(self.writes), 1)
        self.assertEqual(self.mirror.sync.call_args.args[0]["body"], "Edited public Markdown")
        self.pending.assert_called_once()

    def test_three_sparkle_bases_stay_in_one_container(self):
        for arch in ("arm64", "x64"):
            xml = next(a for a in self.release["assets"] if a["name"] == f"macos-{arch}.xml")
            url = xml["browser_download_url"]
            extra = "".join(self.enclosure(f"Aurora-{v}-to-1.1.0-macOS-{arch}.delta",
                                           f'sparkle:deltaFrom="{v}"') for v in ("0.9.8", "0.9.9"))
            data = self.data[url].replace(b"</sparkle:deltas>", extra.encode() + b"</sparkle:deltas>")
            self.data[url] = data
            xml.update(size=len(data), digest="sha256:" + hashlib.sha256(data).hexdigest())
        self.reconcile()
        for arch in ("arm64", "x64"):
            root = ET.fromstring(self.writes[0][f"updates/macos-{arch}.xml"])
            group, = root.findall("channel/item/" + r.NS + "deltas")
            self.assertEqual({a.get(r.NS + "deltaFrom") for a in group}, {"1.0.0", "0.9.8", "0.9.9"})
        self.assertNotIn("baselines.json", self.mirror.sync.call_args.args[1])

    def test_duplicate_or_extra_sparkle_bases(self):
        xml = self.release["assets"][-1]
        url = xml["browser_download_url"]
        raw = self.data[url]
        for versions in (["1.0.0"], ["0.9.7", "0.9.8", "0.9.9"]):
            extra = "".join(self.enclosure(f"Aurora-{v}-to-1.1.0-macOS-x64.delta",
                                            f'sparkle:deltaFrom="{v}"') for v in versions)
            data = raw.replace(b"</sparkle:deltas>", extra.encode() + b"</sparkle:deltas>")
            packages = {}
            for url, content in self.data.items():
                name = url.rsplit("/", 1)[1]
                packages[name] = self.root / name
                packages[name].write_bytes(content)
            with self.assertRaisesRegex(ValueError, "Invalid delta base|Unexpected enclosures"):
                r.appcast(data, "x64", self.tag, "notes", packages, self.key.public_key())

    def test_no_cnb(self):
        self.reconcile(repo="")
        self.assertEqual(len(self.writes), 1)
        self.mirror.sync.assert_not_called()

    def test_edit_cannot_replace_packages(self):
        self.reconcile(repo="")
        for path, data in self.writes[0].items():
            (self.root / path).write_bytes(data)
        self.event["action"] = "edited"
        self.release["body"] = "Edited public Markdown"
        asset = self.release["assets"][0]
        self.data[asset["browser_download_url"]] = b"x" * asset["size"]
        asset["digest"] = "sha256:" + hashlib.sha256(b"x" * asset["size"]).hexdigest()
        with self.assertRaises(ValueError):
            self.reconcile()
        self.assertEqual(len(self.writes), 1)
        self.mirror.sync.assert_not_called()

    def test_dry(self):
        self.reconcile(dry=True)
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_stale_events_and_rollback(self):
        self.event["action"] = "edited"
        self.reconcile()
        self.event["action"] = "published"
        self.date = "2026-01-03T00:00:00Z"
        self.reconcile()
        self.current("v1.10.0")
        self.reconcile()
        self.current(self.tag)
        self.event["release"]["id"] += 1
        self.reconcile()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_no_artifact_does_not_publish(self):
        self.pending.side_effect = ValueError("expired")
        with self.assertRaisesRegex(ValueError, "expired"):
            self.reconcile()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_mutated_pending_feed(self):
        def altered(release, folder):
            self.build_pending(release, folder)
            (folder / "baselines.json").write_bytes(b"{}")
        self.pending.side_effect = altered
        with self.assertRaisesRegex(ValueError, "Pending feed"):
            self.reconcile()
        self.assertFalse(self.writes)

    def test_withdrawal_during_download(self):
        original = r.generate

        def withdraw(*args):
            original(*args)
            self.api.side_effect = None
            self.api.return_value = None

        with patch.object(r, "generate", side_effect=withdraw), self.assertRaises(ValueError):
            self.reconcile()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_same_tag_recreated(self):
        self.event["action"] = "deleted"
        self.api.side_effect = [[], None, dict(self.release, id=43)]
        with self.assertRaises(ValueError):
            self.reconcile()
        self.mirror.withdraw.assert_not_called()

    def test_unpublished_never_reads_latest(self):
        self.event["action"] = "unpublished"
        self.api.side_effect = [[], dict(self.release, draft=True), None]
        self.reconcile()
        self.mirror.withdraw.assert_called_once_with(self.tag)
        self.assertFalse(self.writes)

    def test_missing_xml(self):
        self.release["assets"].pop()
        with self.assertRaisesRegex(ValueError, "macos-x64.xml"):
            self.reconcile()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_changed_main(self):
        with self.assertRaisesRegex(ValueError, "main changed"):
            r.verify_source("different", self.release, True)

    def test_bad_xml(self):
        asset = self.release["assets"][-1]
        url = asset["browser_download_url"]
        original = self.data[url]
        for old, new in [(b"x64", b"arm"), (b"1.1.0", b"2.1.0"), (b"github.com", b"attacker.x"),
                         (b'length="', b'length="9'), (b'From="1.0', b'From="2.0')]:
            self.data[url] = original.replace(old, new)
            asset["digest"] = "sha256:" + hashlib.sha256(self.data[url]).hexdigest()
            asset["size"] = len(self.data[url])
            with self.assertRaises(ValueError):
                self.reconcile()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()

    def test_tampered_signed_files_even_with_matching_sha256(self):
        for asset in self.release["assets"]:
            if asset["name"].endswith((".delta", ".dmg")):
                url = asset["browser_download_url"]
                original = self.data[url]
                self.data[url] = b"x" * len(original)
                asset["digest"] = "sha256:" + hashlib.sha256(self.data[url]).hexdigest()
                with self.assertRaises(InvalidSignature):
                    self.reconcile()
                self.data[url] = original
                asset["digest"] = "sha256:" + hashlib.sha256(original).hexdigest()
        self.assertFalse(self.writes)
        self.mirror.sync.assert_not_called()


class PendingArtifactTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.folder = Path(root.name)
        self.release = dict(id=23, tag_name="v1.2.3", assets=[dict(name="app", digest="test")])
        self.run = dict(path=".github/workflows/prepare-release.yml", head_sha="abc", head_branch="main",
                        head_repository=dict(full_name=r.REPO), event="workflow_dispatch", conclusion="success")
        self.artifact = dict(name="Aurora-feeds-23", id=111, expired=False, workflow_run=dict(id=7))
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as archive:
            archive.writestr("receipt.json", json.dumps(dict(tag="v1.2.3", sha="abc", files=dict(app="test"))))
            for name in r.OUTPUTS:
                archive.writestr(name, b"verified")
        self.artifact["digest"] = "sha256:" + hashlib.sha256(buf.getvalue()).hexdigest()
        self.enterContext(patch.dict(r.os.environ, GH_TOKEN="fake"))
        self.enterContext(patch.object(r, "api", side_effect={
            "commits/v1.2.3": dict(sha="abc"),
            "actions/artifacts?name=Aurora-feeds-23": dict(artifacts=[self.artifact]),
            "actions/runs/7": self.run,
        }.__getitem__))
        self.enterContext(patch.object(r, "urlopen", side_effect=lambda *a, **kw: io.BytesIO(buf.getvalue())))

    def test_exact_artifact(self):
        r.pending_feeds(self.release, self.folder)
        self.assertEqual({p.name for p in self.folder.iterdir()}, set(r.OUTPUTS))

    def test_untrusted_or_expired(self):
        for obj, change in [(self.artifact, dict(expired=True)), (self.artifact, dict(digest="tampered")),
                            (self.run, dict(head_sha="changed")), (self.run, dict(event="pull_request")),
                            (self.run, dict(conclusion="failure")), (self.run, dict(path="other.yml")),
                            (self.release, dict(assets=[]))]:
            with self.subTest(change=change), patch.dict(obj, change), self.assertRaises(ValueError):
                r.pending_feeds(self.release, self.folder)
        self.assertFalse(list(self.folder.iterdir()))


if __name__ == "__main__":
    unittest.main()
