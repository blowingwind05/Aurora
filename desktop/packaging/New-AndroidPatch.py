#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Stage the final signed Android APK and a verified Zstandard patch together."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

LATEST = "https://api.github.com/repos/blowingwind05/Aurora/releases/latest"
DOWNLOAD = "https://github.com/blowingwind05/Aurora/releases/download/"
PACKAGE = "io.github.blowingwind05.aurora"
VERSION = r"[0-9]+\.[0-9]+\.[0-9]+"
MAX_APK = 1024 ** 3


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def previous_asset(release):
    tag = release["tag_name"]
    if (release.get("draft") is not False or release.get("prerelease") is not False
            or not re.fullmatch("v?" + VERSION, tag)):
        raise ValueError("Expected a published stable GitHub release")
    version = tag.removeprefix("v")
    name = f"Aurora-Android-{version}.apk"
    assets = [a for a in release["assets"] if a["name"] == name]
    if len(assets) != 1:
        raise ValueError(f"Expected exactly one {name}")
    asset = assets[0]
    if (asset.get("state") != "uploaded" or asset.get("browser_download_url") != DOWNLOAD + tag + "/" + name
            or type(asset.get("size")) is not int or not 0 < asset["size"] <= MAX_APK
            or not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", asset.get("digest") or "")):
        raise ValueError(f"Invalid GitHub asset metadata for {name}")
    return version, asset


def fetch(url, path, limit):
    # Public release only. Disable curl config, cookies and implicit credentials.
    subprocess.run(["curl", "-q", "--fail", "--silent", "--show-error", "--location",
                    "--proto", "=https", "--max-redirs", "5", "--max-filesize", str(limit),
                    "--connect-timeout", "15", "--max-time", "180", "--retry", "2",
                    "--output", str(path), url], check=True)


def inspect_apk(apk, tools):
    aapt = tools / ("aapt.exe" if os.name == "nt" else "aapt")
    badging = subprocess.check_output([aapt, "dump", "badging", apk]).decode("utf-8", "replace")
    match = re.search(r"^package: name='([^']+)' versionCode='([0-9]+)' versionName='(" +
                      VERSION + r")'", badging, re.MULTILINE)
    if not match or match[1] != PACKAGE:
        raise ValueError(f"Unexpected Android package or version: {apk.name}")
    certs = subprocess.check_output(["java", "-jar", tools / "lib/apksigner.jar",
                                     "verify", "--print-certs", apk]).decode("utf-8", "replace")
    fingerprints = re.findall(r"^Signer #[0-9]+ certificate SHA-256 digest: ([0-9a-fA-F]{64})\r?$",
                              certs, re.MULTILINE)
    if len(fingerprints) != 1:
        raise ValueError(f"Expected one verified signer: {apk.name}")
    return match[3], int(match[2]), fingerprints[0].lower()


def make_patch(base, target, patch, restored):
    expected = sha256(target)
    source = f"--patch-from={base}"
    subprocess.run(["zstd", "-9", "--long=27", source, target, "-o", patch], check=True)
    subprocess.run(["zstd", "-d", "--long=27", source, patch, "-o", restored], check=True)
    if restored.stat().st_size != target.stat().st_size or sha256(restored) != expected:
        raise ValueError("Reconstructed APK does not match the signed target")
    print(f"Verified {target.name}: {target.stat().st_size} bytes, sha256:{expected}")
    print(f"Verified {patch.name}: {patch.stat().st_size} bytes, sha256:{sha256(patch)}")


def stage(target, output, tools, release_json=None, base_apk=None):
    if (release_json is None) != (base_apk is None):
        raise ValueError("Offline verification needs both --release-json and --base-apk")
    if output.exists():
        raise FileExistsError(f"Use a fresh output directory: {output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        if release_json is None:
            release_json = work / "latest.json"
            fetch(LATEST, release_json, 4 * 1024 * 1024)
        previous, asset = previous_asset(json.loads(release_json.read_text(encoding="utf-8-sig")))
        if base_apk is None:
            base_apk = work / asset["name"]
            fetch(asset["browser_download_url"], base_apk, asset["size"])
        if base_apk.stat().st_size != asset["size"] or sha256(base_apk) != asset["digest"][7:].lower():
            raise ValueError("Base APK size or SHA-256 differs from the GitHub release")
        old, old_code, old_signer = inspect_apk(base_apk, tools)
        # Package the exact bytes used for the delta. No subsequent signing or ZIP alignment.
        files = work / "release"
        files.mkdir()
        signed = files / "signed.apk"
        shutil.copyfile(target, signed)
        new, new_code, new_signer = inspect_apk(signed, tools)
        if old != previous or new_code <= old_code or tuple(map(int, new.split("."))) <= tuple(map(int, old.split("."))):
            raise ValueError(f"Expected an upgrade from {previous}, got {old} -> {new}")
        if old_signer != new_signer:
            raise ValueError("Android signing certificate changed")
        signed = signed.rename(files / f"Aurora-Android-{new}.apk")
        patch = files / f"Aurora-Android-{old}-to-{new}.apk.zst"
        print(f"Verified {asset['name']}: {asset['size']} bytes, {asset['digest']}")
        make_patch(base_apk, signed, patch, work / "restored.apk")
        # Create the artifact directory only after the round trip succeeded.
        output.mkdir()
        try:
            signed.rename(output / signed.name)
            patch.rename(output / patch.name)
        except OSError:
            (output / signed.name).unlink(missing_ok=True)
            output.rmdir()
            raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, type=Path, help="Final signed APK")
    parser.add_argument("--output", required=True, type=Path, help="New release artifact directory")
    parser.add_argument("--build-tools", required=True, type=Path, help="Android SDK build-tools version directory")
    parser.add_argument("--release-json", type=Path, help="Offline copy of the previous GitHub release metadata")
    parser.add_argument("--base-apk", type=Path, help="Offline copy of the previous release APK")
    args = parser.parse_args()
    stage(args.target, args.output, args.build_tools, args.release_json, args.base_apk)
