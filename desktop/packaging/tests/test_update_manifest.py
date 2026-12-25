import runpy
import unittest
from pathlib import Path

module = runpy.run_path(str(Path(__file__).parents[1] / "Write-UpdateManifest.py"))
manifest = module["manifest"]


def release(version):
    tag = "v" + version
    return dict(tag_name=tag, body="", draft=False, prerelease=False, assets=[
        asset(tag, f"Aurora-{version}-Setup.exe", "a"),
        asset(tag, f"Aurora-Android-{version}.apk", "b"),
    ])


def asset(tag, name, sha):
    return dict(name=name, size=100, state="uploaded", digest="sha256:" + sha * 64,
                browser_download_url=module["DOWNLOADS"] + tag + "/" + name)


class UpdateManifestTests(unittest.TestCase):
    def setUp(self):
        self.old = release("0.8.2")
        self.old["assets"][1]["digest"] = "sha256:" + "d" * 64
        self.new = release("0.8.3")
        self.patch = asset("v0.8.3", "Aurora-Android-0.8.2-to-0.8.3.apk.zst", "c")
        self.patch["size"] = 5
        self.new["assets"].append(self.patch)

    def test_previous_manifest_and_reexport(self):
        result = manifest(self.new, manifest(self.old))
        delta, = (a for a in result["assets"] if a["name"].endswith(".zst"))
        self.assertEqual(delta["base_digest"], self.old["assets"][1]["digest"])
        self.assertEqual(delta["digest"], self.patch["digest"])
        self.assertEqual(manifest(self.new, result), result)
        self.assertEqual(manifest(self.new, self.old), result)

    def test_missing_or_wrong_base(self):
        for base in [None, release("0.8.1"), dict(self.old, draft=True)]:
            with self.assertRaises(ValueError):
                manifest(self.new, base)

    def test_modified_patch_needs_base_again(self):
        previous = manifest(self.new, self.old)
        self.patch["digest"] = "sha256:" + "f" * 64
        with self.assertRaises(ValueError):
            manifest(self.new, previous)

    def test_mixed_patches(self):
        self.new["assets"].append(asset("v0.8.3", "Aurora-0.8.2-to-0.8.3-Patch.exe", "e"))
        result = manifest(self.new, self.old)
        self.assertEqual(len(result["assets"]), 4)
        self.assertEqual(sum("base_digest" in a for a in result["assets"]), 1)

    def test_dialog_notes_are_independent_of_release_body(self):
        self.new["body"] = "首次安装请下载 `Setup.exe`"
        notes = "更新检查更快。\n下载中断后可换源重试。"
        self.assertEqual(manifest(self.new, self.old, notes=notes)["body"], notes)
        self.assertEqual(manifest(self.new, self.old)["body"], "")
        self.assertEqual(self.new["body"], "首次安装请下载 `Setup.exe`")

    def test_release_comment(self):
        parse = module["release_notes"]
        comment = "<!-- aurora-update-notes\r\n更新更快。\r\n第二行\r\n-->"
        self.assertEqual(parse("Public\n" + comment), ("Public", "更新更快。\n第二行"))
        self.assertEqual(parse("Public"), ("Public", None))
        for invalid in (comment * 2, comment[:-3], "<!-- aurora-update-notes\n -->",
                        "<!-- aurora-update-notes <!-- nested --> -->"):
            with self.assertRaises(ValueError):
                parse(invalid)

    def test_three_direct_deltas_and_rollover(self):
        window = {"releases": []}
        for v in ("0.8.2", "0.8.3", "0.8.4", "0.8.5"):
            old = release(v)
            old["assets"][1]["digest"] = "sha256:" + v[-1] * 64
            window = module["advance_window"](old, window)
        rows = window["releases"]
        self.assertEqual([r["tag_name"] for r in rows], ["v0.8.5", "v0.8.4", "v0.8.3"])
        self.assertFalse(window["mac_multi_delta_ready"])
        target = release("0.8.6")
        for v in ("0.8.3", "0.8.4", "0.8.5"):
            target["assets"].extend([
                asset("v0.8.6", f"Aurora-Android-{v}-to-0.8.6.apk.zst", "a"),
                asset("v0.8.6", f"Aurora-{v}-to-0.8.6-Patch.exe", "b")])
        published = manifest(target, rows[0], baselines=rows)
        self.assertEqual(len(published["assets"]), 8)
        for a in published["assets"]:
            if a["name"].endswith(".zst"):
                self.assertEqual(a["base_digest"], "sha256:" + a["name"].split("-")[2][-1] * 64)
        moved = module["advance_window"](target, window)
        self.assertTrue(moved["mac_multi_delta_ready"])
        self.assertEqual([r["tag_name"] for r in moved["releases"]], ["v0.8.6", "v0.8.5", "v0.8.4"])
        self.assertEqual(len(moved["releases"][0]["assets"]), 2)
        self.assertEqual(module["advance_window"](target, moved), moved)
        self.assertEqual(manifest(target, published, baselines=moved["releases"]), published)
        target["assets"].append(asset("v0.8.6", "Aurora-0.8.2-to-0.8.6-Patch.exe", "c"))
        with self.assertRaises(ValueError):
            manifest(target, rows[0], baselines=rows)

    def test_invalid_delta(self):
        self.patch["browser_download_url"] = "https://example.com/file"
        with self.assertRaises(ValueError):
            manifest(self.new, self.old)


if __name__ == "__main__":
    unittest.main()
