"""Assemble one main run in Actions. Only 'draft' has a repository write token."""
import json
import os
from pathlib import Path
import plistlib
import re
import runpy
import subprocess
import sys
import xml.etree.ElementTree as ET

from sync_cnb import ROOT, FEEDS, check, release_body, sha256

REPO = "blowingwind05/Aurora"
export = runpy.run_path(str(ROOT / "desktop/packaging/Write-UpdateManifest.py"))


def target(root):
    def match(path, pattern):
        return re.search(pattern, (root / path).read_text(encoding="utf8")).group(1)

    version = match("desktop/CMakeLists.txt", r"project\(Aurora VERSION ([0-9]+\.[0-9]+\.[0-9]+) ")
    plist = plistlib.loads((root / "desktop/packaging/Info.plist").read_bytes())
    android = match("mobile/android/app/build.gradle.kts", r'versionName\s*=\s*"([^"]+)"')
    ios = match("mobile/ios/project.yml", r'MARKETING_VERSION:\s*"([^"]+)"')
    check(version == android == ios == plist["CFBundleVersion"] == plist["CFBundleShortVersionString"],
          "Platform versions disagree")
    return version


def description(public, notes):
    public, notes = [x.replace("\\n", "\n").strip() for x in (public, notes)]
    check(public and notes and not any(ord(c) < 32 and c not in "\n\t" for c in notes),
          "Provide release text and plain update notes")
    return public, notes


def collect(root, version, window):
    """Use only known publication names, never the raw build folders or debug packages."""
    origins = {r["tag_name"].removeprefix("v") for r in window["releases"]}
    win = "Aurora-Windows-release"
    apk = "Aurora-Android-release"
    required = {f"Aurora-{version}-Setup.exe": win, f"Aurora-Android-{version}.apk": apk,
                "Aurora-iOS-arm64-test-unsigned.ipa": "Aurora-iOS-arm64-test-unsigned"}
    optional = {}
    for old in origins:
        optional[f"Aurora-{old}-to-{version}-Patch.exe"] = win
        optional[f"Aurora-Android-{old}-to-{version}.apk.zst"] = apk
    for arch in ("arm64", "x64"):
        mac = f"Aurora-macOS-{arch}-sparkle"
        required[f"Aurora-{version}-macOS-{arch}.dmg"] = mac
        required[f"macos-{arch}.xml"] = mac
        for old in origins:
            optional[f"Aurora-{old}-to-{version}-macOS-{arch}.delta"] = mac
    allowed = required | optional
    files = {}
    for folder in set(required.values()):
        for path in (root / folder).rglob("*"):
            if path.is_dir() or path.name.endswith(".sha256"):
                continue
            check(allowed.get(path.name) == folder and not path.is_symlink()
                  and path.name not in files and path.stat().st_size, f"Unexpected package: {path.name}")
            files[path.name] = path
    check(required.keys() <= files.keys(), f"Missing packages: {sorted(required.keys() - files.keys())}")
    for n, file in files.items():
        if n.endswith(".exe"):
            with file.open("rb") as stream:
                check(stream.read(2) == b"MZ", f"Invalid executable: {n}")
            checksum = file.with_name(n + ".sha256").read_text(encoding="utf-8-sig").split()
            check(checksum == [sha256(file), n], f"Windows checksum mismatch: {n}")
    return files


def verify(root, version, body, notes):
    import release_updates as feeds
    from verify_mobile import verify_android, verify_ios

    window = export["read_window"](ROOT / "updates/baselines.json")
    files = collect(root, version, window)
    verify_android(files[f"Aurora-Android-{version}.apk"], version)
    verify_ios(files["Aurora-iOS-arm64-test-unsigned.ipa"], version)
    tag = "v" + version
    assets = [dict(name=n, size=p.stat().st_size, digest="sha256:" + sha256(p),
                   state="uploaded", browser_download_url=export["DOWNLOADS"] + tag + "/" + n)
              for n, p in sorted(files.items()) if n not in FEEDS]
    preview = dict(tag_name=tag, draft=False, prerelease=False, assets=assets,
                   body=release_body(tag, files, body, export["DOWNLOADS"]))
    previous = json.loads((ROOT / "updates/latest.json").read_bytes())
    pending = root / "pending"
    pending.mkdir(exist_ok=True)
    feeds.generate(preview, previous, notes, files, pending)
    referenced = {e.attrib["url"].split("/")[-1] for n in FEEDS[1:]
                  for e in ET.parse(pending / n).iter("enclosure")}
    check(referenced == {n for n in files if n.endswith((".dmg", ".delta"))}, "Unreferenced Mac package")
    receipt = {"tag": tag, "sha": os.environ["GITHUB_SHA"],
               "files": {a["name"]: a["digest"] for a in assets}}
    (pending / "receipt.json").write_text(json.dumps(receipt), encoding="utf8")
    return preview


def gh(path, *args, data=None):
    command = ["gh", "api", path, *args]
    if data is not None:
        command.extend(["--method", "POST", "--input", "-"])
    return json.loads(subprocess.check_output(command, input=json.dumps(data).encode() if data else None))


def compare(release, planned, sha):
    check(release["draft"] and release["tag_name"] == planned["tag_name"] and
          release["target_commitish"] == sha and release["body"].replace("\r\n", "\n") == planned["body"],
          "Conflicting release or edited draft; review on GitHub")
    wanted = {a["name"]: a for a in planned["assets"]}
    for existing in release["assets"]:
        match = wanted.pop(existing["name"], None)
        check(match and all(existing[k] == match[k] for k in ("size", "state", "digest")),
              f"Conflicting draft attachment: {existing['name']}")
    return wanted


def draft(root, planned, sha):
    api = f"repos/{REPO}"
    tag = planned["tag_name"]
    check(gh(api + "/git/ref/heads/main")["object"]["sha"] == sha, "main moved; start a new run")
    matches = [r for r in gh(api + "/releases?per_page=100") if r["tag_name"] == tag]
    check(len(matches) <= 1, "Multiple matching drafts")
    if matches:
        release = matches[0]
    else:
        release = gh(api + "/releases", data=dict(tag_name=tag, draft=True, target_commitish=sha,
                                                   name="Aurora " + tag[1:], body=planned["body"]))
    rid = int(release["id"])
    files = collect(root, tag[1:], export["read_window"](ROOT / "updates/baselines.json"))
    for name, expected in compare(release, planned, sha).items():
        check(sha256(files[name]) == expected["digest"][7:], "File changed since verification")
        asset = gh(f"https://uploads.github.com/{api}/releases/{rid}/assets?name={name}",
                   "--method", "POST", "-H", "Content-Type: application/octet-stream",
                   "--input", str(files[name]))
        check(asset["digest"] == expected["digest"], f"Upload mismatch: {name}")
    check(not compare(gh(f"{api}/releases/{rid}"), planned, sha), "Incomplete draft")
    return rid, release.get("html_url") or f"https://github.com/{REPO}/releases"


def main():
    check(os.environ["GITHUB_REPOSITORY"] == REPO and os.environ["GITHUB_REF"] == "refs/heads/main"
          and os.environ["GITHUB_EVENT_NAME"] == "workflow_dispatch", "Expected manual main run")
    version = target(ROOT)
    action = sys.argv[1]
    if action == "draft":
        root = Path(sys.argv[2])
        planned = json.loads((root / "verified.json").read_bytes())
        check(planned["tag_name"] == "v" + version, "Unexpected version")
        rid, link = draft(root, planned, os.environ["GITHUB_SHA"])
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf8") as output:
            print(f"artifact=Aurora-feeds-{rid}", file=output)
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf8") as summary:
            print(f"[Review Aurora {version} draft]({link})", file=summary)
        return
    body, notes = description(os.environ["RELEASE_NOTES"], os.environ["UPDATE_NOTES"])
    if action == "plan":
        last = json.loads((ROOT / "updates/latest.json").read_bytes())["tag_name"].removeprefix("v")
        check(tuple(map(int, version.split("."))) > tuple(map(int, last.split("."))),
              "Bump all platform versions before preparing a new release")
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf8") as outputs:
            print(f"prefix={export['DOWNLOADS']}v{version}/", file=outputs)
        return
    check(action == "verify", "Unknown operation")
    root = Path(sys.argv[2])
    release = verify(root, version, body, notes)
    (root / "verified.json").write_text(json.dumps(release), encoding="utf8")
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf8") as summary:
        print(f"### Aurora {version} · {os.environ['GITHUB_SHA']}\n", file=summary)
        for a in release["assets"]:
            print(f"- {a['name']} · {a['size']:,} bytes · " + chr(96) + a['digest'] + chr(96), file=summary)


if __name__ == "__main__":
    main()
