#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Export the published release metadata used by Windows, Android and iOS."""
import argparse
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
DOWNLOADS = "https://github.com/blowingwind05/Aurora/releases/download/"


def manifest(release):
    tag = release["tag_name"]
    if release["draft"] is not False or release["prerelease"] is not False or not re.fullmatch(r"v?\d+\.\d+\.\d+", tag):
        raise ValueError("Expected a published stable release")
    version = tag.lstrip("v")
    required = {f"Aurora-{version}-Setup.exe", f"Aurora-Android-{version}.apk"}
    patch = re.compile(r"Aurora-\d+\.\d+\.\d+-to-" + re.escape(version) + r"-Patch\.exe")
    files = {}
    for asset in release["assets"]:
        name = asset["name"]
        if name not in required and not patch.fullmatch(name):
            continue
        if (name in files or asset["state"] != "uploaded" or
                asset["browser_download_url"] != DOWNLOADS + tag + "/" + name or
                not re.fullmatch(r"sha256:[a-fA-F0-9]{64}", asset.get("digest") or "") or
                type(asset["size"]) is not int or asset["size"] <= 0):
            raise ValueError(f"Invalid release file: {name}")
        files[name] = {k: asset[k] for k in ("name", "size", "digest", "browser_download_url")}
    if not required.issubset(files):
        raise ValueError(f"Missing release files: {required - files.keys()}")
    return {"tag_name": tag, "draft": False, "prerelease": False,
            "body": release.get("body") or "", "assets": [files[k] for k in sorted(files)]}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release", type=Path, help="GitHub release JSON saved after publishing")
    args = parser.parse_args()
    data = manifest(json.loads(args.release.read_text(encoding="utf-8-sig")))
    target = ROOT / "updates/latest.json"
    target.write_bytes((json.dumps(data, ensure_ascii=False, indent=2) + "\n").encode())
    print(target, data["tag_name"])
