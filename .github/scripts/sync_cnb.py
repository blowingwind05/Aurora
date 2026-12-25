"""Mirror the latest GitHub release and its static feeds, without rebuilding."""
import argparse
import base64
import subprocess
import time
import hashlib
import json
import os
import re
import shutil
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from urllib.error import HTTPError
from urllib.parse import urljoin, urlsplit
from urllib.request import Request, urlopen

FEEDS = ("latest.json", "macos-arm64.xml", "macos-x64.xml")
ROOT = Path(__file__).resolve().parents[2]
SPARKLE = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"


def check(condition, message):
    if not condition:
        raise ValueError(message)


def release_body(tag, files, body, origin):
    """Render only complete installers. Keep the author's Markdown below the table."""
    check(re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag), "Unexpected version")
    version = tag[1:]
    packages = (
        ("Windows x64", "下载安装程序", f"Aurora-{version}-Setup.exe"),
        ("macOS · Apple 芯片", "下载 DMG", f"Aurora-{version}-macOS-arm64.dmg"),
        ("macOS · Intel（测试版）", "下载 DMG", f"Aurora-{version}-macOS-x64.dmg"),
        ("Android", "下载 APK", f"Aurora-Android-{version}.apk"),
        ("iOS（测试版，需自行签名）", "下载 IPA", "Aurora-iOS-arm64-test-unsigned.ipa"),
    )
    rows = [f"| {platform} | [{label}]({origin}{tag}/{name}) |"
            for platform, label, name in packages if name in files]
    if not rows:
        return body
    header = "## 下载安装\n\n| 平台 | 安装包 |\n| --- | --- |\n"
    notes = body.replace("\r\n", "\n")
    if notes.startswith(header):
        # Regenerate only the leading table, not other links in the release notes.
        notes = notes[len(header):].partition("\n\n")[2]
    if notes and not notes.startswith("#"):
        notes = "## 更新内容\n\n" + notes
    return header + "\n".join(rows) + ("\n\n" + notes if notes else "")


def sha256(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(asset, github, folder, local=None):
    name = asset["name"]
    check(re.fullmatch(r"Aurora[-.a-zA-Z0-9_]+", name) and asset["state"] == "uploaded"
          and asset["browser_download_url"] == github + name, f"Invalid asset: {name}")
    path = (local or folder) / name
    if not local:
        with urlopen(github + name, timeout=120) as response, path.open("wb") as out:
            shutil.copyfileobj(response, out, 1024 * 1024)
    digest = sha256(path)
    check(path.stat().st_size == asset["size"] and "sha256:" + digest == asset["digest"],
          f"GitHub digest mismatch: {name}")
    print("Verified", name, flush=True)
    return path, digest


def prepare(release, updates, folder, repo, local=None, mirror_repo="", allow_pending=False):
    tag = release["tag_name"]
    check(re.fullmatch(r"v\d+\.\d+\.\d+", tag) and not release["draft"]
          and not release["prerelease"], "Expected a stable release")
    github = f"https://github.com/{repo}/releases/download/{tag}/"
    # Release XML files are inputs. Only publish the rewritten feeds under these names.
    assets = {a["name"]: a for a in release["assets"] if a["name"] not in FEEDS[1:]}
    feeds = {p.name: p for p in (updates / name for name in FEEDS)}
    check(assets and len({a["name"] for a in release["assets"]}) == len(release["assets"])
          and not assets.keys() & feeds.keys(),
          "Empty release or duplicate names")
    manifest = json.loads(feeds["latest.json"].read_bytes())
    if allow_pending and (manifest["tag_name"] != tag or any(
            ET.parse(p).findtext("./channel/item/" + SPARKLE + "version") != tag[1:]
            for p in feeds.values() if p.suffix == ".xml")):
        print("Feeds pending; mirror packages now and append feeds on main push")
        feeds.clear()
        manifest = {"assets": []}
    else:
        check(manifest["tag_name"] == tag and manifest["assets"], "Update manifest out of date")
    for item in manifest["assets"]:
        name = item["name"]
        check(all(assets[name][k] == item[k] for k in ("size", "digest", "browser_download_url")),
              f"Update manifest mismatch: {name}")
    for name, path in feeds.items():
        if name.endswith(".xml"):
            item = ET.parse(path).find("./channel/item")
            check(item is not None and item.findtext(SPARKLE + "version") == tag[1:]
                  and item.find("enclosure") is not None, f"Stale feed: {name}")
            for entry in item.iter("enclosure"):
                url = entry.get("url", "")
                pkg = assets[url.split("/")[-1]]
                check(url == pkg["browser_download_url"] and int(entry.get("length")) == pkg["size"]
                      and entry.get(SPARKLE + "edSignature"), f"Invalid enclosure: {name}")

    if mirror_repo:
        base = f"https://cnb.cool/{mirror_repo}/-/releases/download/{tag}/"
        for name, path in feeds.items():
            # Keep Sparkle signatures and hashes. Only change the asset origin.
            copy = folder / name
            if name.endswith(".xml"):
                copy.write_bytes(path.read_bytes().replace(('url="' + github).encode(),
                                                           ('url="' + base).encode()))
            else:
                for asset in manifest["assets"]:
                    asset["browser_download_url"] = base + asset["name"]
                copy.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                                encoding="utf-8")
            feeds[name] = copy
    files = {name: download(asset, github, folder, local) for name, asset in assets.items()}
    files.update({name: (path, sha256(path)) for name, path in feeds.items()})
    return files


class Mirror:
    def __init__(self, repo, token, guard=lambda: None):
        self.guard = guard
        check(re.fullmatch(r"[\w.-]+(?:/[\w.-]+)+", repo, re.ASCII)
              and not {".", ".."}.intersection(repo.split("/")) and token, "Set CNB_REPO and CNB_TOKEN")
        self.repo = repo
        self.public = f"https://cnb.cool/{repo}/-/releases/download/"
        self.base = f"https://api.cnb.cool/{repo}/-/releases"
        self.token = token

    def api(self, path, data=None, method=None):
        req = Request(self.base + path, method=method, headers={"Content-Type": "application/json", "Accept": "application/json"},
                      data=json.dumps(data).encode() if data is not None else None)
        req.add_unredirected_header("Authorization", "Bearer " + self.token)
        with urlopen(req, timeout=90) as response:
            body = response.read()
            return json.loads(body) if body and body.lstrip().startswith(b"{") else None

    def upload(self, rid, file):
        ticket = self.api(rid + "/asset-upload-url", {
            "asset_name": file.name, "size": file.stat().st_size, "overwrite": False, "ttl": 0})
        confirm = urljoin(self.base + "/", ticket["verify_url"])
        check(confirm.startswith(self.base + rid + "/asset-upload-confirmation/")
              and urlsplit(ticket["upload_url"]).scheme == "https", "Unexpected upload ticket")
        with file.open("rb") as stream:
            req = Request(ticket["upload_url"], data=stream, method="PUT",
                          headers={"Content-Length": str(file.stat().st_size),
                                   "Content-Type": "application/octet-stream"})
            with urlopen(req, timeout=300):
                pass
        self.api(confirm[len(self.base):], method="POST")

    def verify(self, tag, asset, path, digest):
        check(asset["size"] == path.stat().st_size, f"CNB size mismatch: {path.name}")
        if (asset.get("hash_algo") or "").lower().replace("-", "") == "sha256":
            actual = asset["hash_value"].lower()
        else:
            req = Request(f"{self.base}/download/{tag}/{path.name}")
            req.add_unredirected_header("Authorization", "Bearer " + self.token)
            with urlopen(req, timeout=120) as response:
                actual = hashlib.file_digest(response, "sha256").hexdigest()
        check(actual == digest, f"CNB digest mismatch: {path.name}")

    def publish_feeds(self, tag, files):
        if not all(name in files for name in FEEDS):
            return
        release = self.api("/tags/" + tag)
        check(release["tag_name"] == tag and not release["draft"], "Release not available")
        origin = f"https://cnb.cool/{self.repo}"
        auth = base64.b64encode(("cnb:" + self.token).encode()).decode()
        env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GIT_CONFIG_COUNT="1",
                   GIT_CONFIG_KEY_0="http.https://cnb.cool/.extraheader",
                   GIT_CONFIG_VALUE_0="Authorization: Basic " + auth)
        with tempfile.TemporaryDirectory() as tmp:
            def git(*args):
                return subprocess.run(["git", *args], env=env, cwd=tmp, check=True,
                                      stdout=subprocess.PIPE, timeout=90).stdout

            git("clone", "--quiet", "--depth=1", "--branch=main", origin + ".git", ".")
            dest = Path(tmp) / "updates"
            check(not dest.is_symlink(), "Unexpected updates symlink")
            dest.mkdir(exist_ok=True)
            for name in FEEDS:
                check(not (dest / name).is_symlink(), "Unexpected feed symlink")
                shutil.copyfile(files[name][0], dest / name)
            git("add", "--", *("updates/" + name for name in FEEDS))
            if git("diff", "--cached", "--name-only"):
                git("-c", "user.name=Aurora", "-c", "user.email=blowingwind05@users.noreply.github.com",
                    "commit", "-qm", "Sync Aurora update feeds " + tag)
                self.guard()
                git("push", "origin", "HEAD:main")
        for name in FEEDS:
            url = f"{origin}/-/git/raw/main/updates/{name}"
            for delay in (0, 3, 10, 30):
                time.sleep(delay)
                try:
                    with urlopen(url, timeout=30) as response:
                        if response.read(1024 * 1024) == files[name][0].read_bytes():
                            break
                except HTTPError as error:
                    if error.code != 404:
                        raise
            else:
                raise ValueError("Public feed not refreshed: " + name)
            print("Public feed OK", name)

    def check_public(self, tag, files):
        for name, (path, digest) in files.items():
            req = Request(self.public + tag + "/" + name, headers={"Accept-Encoding": "identity"})
            if path.suffix not in (".json", ".xml"):
                req.add_header("Range", "bytes=0-4095")
            with urlopen(req, timeout=60) as response, path.open("rb") as original:
                check(urlsplit(response.url).scheme == "https", "Insecure download redirect")
                if req.has_header("Range"):
                    count = min(4096, path.stat().st_size)
                    check(response.read(count) == original.read(count), f"Public download mismatch: {name}")
                    if response.status != 206 or response.getheader("Content-Range") != (
                            f"bytes 0-{count - 1}/{path.stat().st_size}"):
                        print("No verified Range support:", name)
                else:
                    check(response.read(path.stat().st_size + 1) == original.read(),
                          f"Public feed mismatch: {name}")
            print("Public download OK", name)

    def withdraw(self, tag):
        check(re.fullmatch(r"v\d+\.\d+\.\d+", tag), "Unexpected version")
        try:
            release = self.api("/tags/" + tag)
        except HTTPError as exc:
            if exc.code == 404:
                return
            raise
        check(release["tag_name"] == tag and not release["draft"] and not release["prerelease"],
              "Expected published CNB mirror")
        self.guard()
        self.api("/" + str(release["id"]), method="DELETE")
        print("Withdrawn", tag)

    def sync(self, source, files, latest=True, allow_publish=True):
        self.guard()
        tag = source["tag_name"]
        notes = {"name": source["name"] or tag,
                 "body": release_body(tag, files, source["body"] or "", self.public)}
        try:
            target = self.api("/tags/" + tag)
        except HTTPError as exc:
            if exc.code != 404 or not allow_publish:
                raise
            target = self.api("", {"tag_name": tag, "target_commitish": "main",
                                   **notes, "draft": True, "make_latest": "false"})
        check(target["tag_name"] == tag and not target["prerelease"], "Unexpected CNB release")
        check(allow_publish or not target["draft"], "An edit cannot publish a draft")
        rid = "/" + str(target["id"])
        existing = {a["name"]: a for a in target.get("assets") or []}
        if "latest.json" not in files:
            for key in FEEDS:
                existing.pop(key, None)
        check(existing.keys() <= files.keys(), "Unexpected files on CNB")
        for name, asset in existing.items():
            # Versioned feed attachments are snapshots. The stable URLs track later edits.
            if target["draft"] or name not in FEEDS:
                self.verify(tag, asset, *files[name])
        missing = files.keys() - existing.keys()
        if not target["draft"]:
            check(missing <= set(FEEDS), "Published CNB release differs")
        if any((target.get(k) or "") != v for k, v in notes.items()):
            self.guard()
            self.api(rid, notes, "PATCH")
            saved = self.api(rid)
            check(all((saved.get(k) or "").replace("\r\n", "\n") == v for k, v in notes.items()),
                  "CNB release notes mismatch")
            print("Verified CNB release notes", tag)
        if not allow_publish:
            return
        if not target["draft"]:
            for name in sorted(missing):
                self.upload(rid, files[name][0])
            if missing:
                uploaded = {a["name"]: a for a in self.api(rid)["assets"]}
                for name in missing:
                    self.verify(tag, uploaded[name], *files[name])
            if latest:
                check(self.api("/latest")["tag_name"] == tag, "Check CNB latest release")
            print("Mirror up to date", tag)
            return
        for name, (path, digest) in files.items():
            if name not in existing:
                print("Uploading", name, flush=True)
                self.upload(rid, path)
        current = self.api(rid)
        uploaded = {a["name"]: a for a in current["assets"]}
        check(current["draft"] and uploaded.keys() == files.keys(), "Incomplete CNB draft")
        for name in uploaded.keys() - existing.keys():
            self.verify(tag, uploaded[name], *files[name])
        self.guard()
        self.api(rid, {"draft": False, "make_latest": "true" if latest else "false"}, "PATCH")
        if latest:
            check(self.api("/latest")["tag_name"] == tag, "Check CNB latest release")
        print("Published", tag)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path, nargs="?")
    parser.add_argument("--withdraw")
    parser.add_argument("--historical", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--local", type=Path, help="Use existing downloads for offline validation")
    parser.add_argument("--allow-pending-feeds", action="store_true")
    args = parser.parse_args()
    repo = os.getenv("CNB_REPO", "")
    mirror = None if args.dry_run else Mirror(repo, os.getenv("CNB_TOKEN", ""))
    if args.withdraw:
        check(os.getenv("GITHUB_EVENT_NAME") == "release" and mirror, "Expected GitHub release event")
        event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_bytes())
        check(event["action"] == "deleted" and event["release"]["tag_name"] == args.withdraw,
              "Unexpected deletion event")
        mirror.withdraw(args.withdraw)
        raise SystemExit(0)
    release = json.loads(args.metadata.read_text(encoding="utf-8-sig"))
    with tempfile.TemporaryDirectory() as tmp:
        files = prepare(release, ROOT / "updates", Path(tmp),
                        os.getenv("GITHUB_REPOSITORY", "blowingwind05/Aurora"), args.local, repo, args.allow_pending_feeds)
        print(f"Ready: {len(files)} files")
        if mirror:
            mirror.sync(release, files, latest=not args.historical)
            mirror.check_public(release["tag_name"], {k: v for k, v in files.items() if k not in FEEDS})
            mirror.publish_feeds(release["tag_name"], files)
