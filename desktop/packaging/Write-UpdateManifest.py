#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Export the published release metadata used by Windows, Android and iOS."""
import argparse
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
DOWNLOADS = "https://github.com/blowingwind05/Aurora/releases/download/"


def release_notes(body):
    """Return public Markdown and optional app text without any fallback."""
    body = (body or "").replace("\r\n", "\n").replace("\r", "\n")
    markers = list(re.finditer(r"<!--\s*aurora-update-notes\b", body, re.I))
    if not markers:
        return body, None
    match = re.fullmatch(r"<!--\s*aurora-update-notes[ \t]*\n(.*?)-->(.*)",
                         body[markers[0].start():], re.S)
    if len(markers) != 1 or not match or not match[1].strip() or "<!--" in match[1]:
        raise ValueError("Expected one non-empty aurora-update-notes comment")
    notes = match[1].strip()
    if any(ord(c) < 32 and c not in "\n\t" for c in notes):
        raise ValueError("Invalid control character in update notes")
    return (body[:markers[0].start()] + match[2]).strip(), notes


WINDOW_SIZE = 3


def read_window(path):
    if not path.exists():
        return {"releases": [], "mac_multi_delta_ready": False}
    data = json.loads(path.read_bytes())
    rows = data["releases"]
    if not isinstance(rows, list) or len(rows) > WINDOW_SIZE:
        raise ValueError("Invalid baseline count")
    tags = [row["tag_name"] for row in rows]
    if len(set(tags)) != len(tags) or any(not re.fullmatch(r"v?\d+\.\d+\.\d+", t) for t in tags):
        raise ValueError("Invalid baseline tags")
    return data


def advance_window(release, window):
    """Keep just the published full packages' metadata, newest first."""
    tag = release["tag_name"]
    if release.get("draft") is not False or release.get("prerelease") is not False or not re.fullmatch(r"v?\d+\.\d+\.\d+", tag):
        raise ValueError("Expected a published stable release")
    v = tag.removeprefix("v")
    names = {f"Aurora-{v}-Setup.exe", f"Aurora-Android-{v}.apk",
             f"Aurora-{v}-macOS-arm64.dmg", f"Aurora-{v}-macOS-x64.dmg"}
    full = []
    for a in release["assets"]:
        if a["name"] not in names:
            continue
        if (a["state"] != "uploaded" or a["browser_download_url"] != DOWNLOADS + tag + "/" + a["name"]
                or type(a["size"]) is not int or a["size"] <= 0
                or not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", a["digest"])):
            raise ValueError("Invalid baseline asset")
        names.remove(a["name"])
        full.append({k: a[k] for k in ("name", "size", "digest", "browser_download_url")})
    current = dict(tag_name=tag, draft=False, prerelease=False, assets=sorted(full, key=lambda a: a["name"]))
    rows = window["releases"]
    if rows and rows[0]["tag_name"] == tag:
        return window  # An edit must not evict the oldest base or change its digest.
    number = tuple(map(int, v.split(".")))
    older = [r for r in rows if tuple(map(int, r["tag_name"].lstrip("v").split("."))) < number]
    return {"mac_multi_delta_ready": number > (0, 8, 5), "releases": [current, *older[:WINDOW_SIZE - 1]]}


def android_base(previous, version, delta, delta_digest):
    if not previous or previous["draft"] or previous["prerelease"]:
        raise ValueError("Expected previous stable Android release")
    tag = previous["tag_name"]
    if tag.lstrip("v") == version:
        name = f"Aurora-Android-{version}.apk"
        asset = next((a for a in previous["assets"] if a["name"] == name), {})
        digest = asset.get("digest")
        if (asset.get("browser_download_url") != DOWNLOADS + tag + "/" + name or
                asset.get("state", "uploaded") != "uploaded"):
            raise ValueError("Invalid Android base APK")
    else:
        # Re-exporting the same release after edits to its notes.
        digest = next((a.get("base_digest") for a in previous["assets"]
                       if a["name"] == delta and a["digest"] == delta_digest), None)
    if not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", digest or ""):
        raise ValueError("Missing Android base APK digest; pass --base-release")
    return digest


def manifest(release, previous=None, *, notes="", baselines=()):
    # The in-app dialog only displays plain text. Never import the Release page.
    notes = notes.strip()

    tag = release["tag_name"]
    if release["draft"] is not False or release["prerelease"] is not False or not re.fullmatch(r"v?\d+\.\d+\.\d+", tag):
        raise ValueError("Expected a published stable release")
    version = tag.lstrip("v")
    required = {f"Aurora-{version}-Setup.exe", f"Aurora-Android-{version}.apk"}
    patch = re.compile(r"Aurora-(\d+\.\d+\.\d+)-to-" + re.escape(version) + r"-Patch\.exe")
    android = re.compile(r"Aurora-Android-(\d+\.\d+\.\d+)-to-" + re.escape(version) + r"\.apk\.zst")
    files = {}
    history = {r["tag_name"].lstrip("v"): r for r in baselines}
    counts = {patch: 0, android: 0}
    for asset in release["assets"]:
        name = asset["name"]
        delta = android.fullmatch(name)
        if name not in required and not patch.fullmatch(name) and not delta:
            continue
        if (name in files or asset["state"] != "uploaded" or
                asset["browser_download_url"] != DOWNLOADS + tag + "/" + name or
                not re.fullmatch(r"sha256:[a-fA-F0-9]{64}", asset.get("digest") or "") or
                type(asset["size"]) is not int or asset["size"] <= 0):
            raise ValueError(f"Invalid release file: {name}")
        files[name] = {k: asset[k] for k in ("name", "size", "digest", "browser_download_url")}
        match = delta or patch.fullmatch(name)
        if match:
            counts[match.re] += 1
            base = match.group(1)
            if counts[match.re] > WINDOW_SIZE or tuple(map(int, base.split("."))) >= tuple(map(int, version.split("."))):
                raise ValueError("Invalid delta window")
            if delta:
                files[name]["base_digest"] = android_base(history.get(base, previous), base, name, asset["digest"])
    if not required.issubset(files):
        raise ValueError(f"Missing release files: {required - files.keys()}")
    return {"tag_name": tag, "draft": False, "prerelease": False,
            "body": notes, "assets": [files[k] for k in sorted(files)]}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release", type=Path, help="GitHub release JSON saved after publishing")
    parser.add_argument("--base-release", type=Path, help="Previous release JSON or its update manifest")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--release-notes", action="store_true", help="Read aurora-update-notes comment")
    source.add_argument("--notes-file", type=Path,
                        help="UTF-8 plain text shown in the Windows and Android update dialogs")
    args = parser.parse_args()
    release = json.loads(args.release.read_text(encoding="utf-8-sig"))
    notes = (release_notes(release.get("body"))[1] if args.release_notes
             else args.notes_file.read_text(encoding="utf-8-sig").strip())
    if not notes:
        parser.error("Provide in-app update notes")
    target = ROOT / "updates/latest.json"
    base = args.base_release or target
    previous = json.loads(base.read_text(encoding="utf-8-sig")) if base.exists() else None
    index = target.with_name("baselines.json")
    window = read_window(index)
    data = manifest(release, previous, notes=notes, baselines=window["releases"])
    updated = advance_window(release, window)
    index.write_bytes((json.dumps(updated, indent=2) + "\n").encode())
    target.write_bytes((json.dumps(data, ensure_ascii=False, indent=2) + "\n").encode())
    print(target, data["tag_name"])
