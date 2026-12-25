#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Stage the final signed Android APK and up to three verified Zstandard patches together."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

MANIFEST = Path(__file__).resolve().parents[2] / "updates/latest.json"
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
    if (asset.get("state", "uploaded") != "uploaded" or asset.get("browser_download_url") != DOWNLOAD + tag + "/" + name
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


def baselines():
    index = MANIFEST.with_name("baselines.json")
    try:
        data = json.loads(index.read_text(encoding="utf-8-sig"))
    except FileNotFoundError:
        return [json.loads(MANIFEST.read_text(encoding="utf-8-sig"))]
    releases = data.get("releases") if isinstance(data, dict) else None
    if not isinstance(releases, list) or len(releases) > 3:
        raise ValueError("Expected a releases array with at most three baselines")
    return releases


def version_key(version):
    return tuple(map(int, version.split(".")))


def prepare_base(asset, work, base_apk=None):
    if base_apk is None:
        base_apk = work / asset["name"]
        fetch(asset["browser_download_url"], base_apk, asset["size"])
    if base_apk.stat().st_size != asset["size"] or sha256(base_apk) != asset["digest"][7:].lower():
        raise ValueError("Base APK size or SHA-256 differs from the GitHub release")
    return base_apk


def build_delta(previous, base, signed, target_info, tools, work):
    old, old_code, old_signer = inspect_apk(base, tools)
    new, new_code, new_signer = target_info
    if old != previous or new_code <= old_code or version_key(new) <= version_key(old):
        raise ValueError(f"Expected an upgrade from {previous}, got {old} -> {new}")
    if old_signer != new_signer:
        raise ValueError("Android signing certificate changed")
    patch = work / f"Aurora-Android-{old}-to-{new}.apk.zst"
    make_patch(base, signed, patch, work / "restored.apk")
    if patch.stat().st_size > signed.stat().st_size * 0.8:
        print(f"Skipping oversized Android delta: {patch.name}")
        return
    patch.rename(signed.parent / patch.name)


def build_window(releases, signed, target_info, tools, work):
    # Overlap bounded downloads, but run only one memory-intensive zstd job at a time.
    pending = {}
    seen = set()
    with ThreadPoolExecutor(max_workers=3) as pool:
        for position, release in enumerate(releases, 1):
            try:
                previous, asset = previous_asset(release)
                if previous in seen or version_key(previous) >= version_key(target_info[0]):
                    print(f"Skipping duplicate or non-older Android baseline {previous}")
                    continue
                seen.add(previous)
            except (KeyError, TypeError, ValueError, AttributeError) as exc:
                print(f"Warning: skipping Android baseline #{position}: {exc}", file=sys.stderr)
                continue
            folder = work / str(position)
            folder.mkdir()
            pending[pool.submit(prepare_base, asset, folder)] = previous, folder

        for future in as_completed(pending):
            previous, folder = pending[future]
            try:
                build_delta(previous, future.result(), signed, target_info, tools, folder)
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                print(f"Warning: skipping Android baseline {previous}: {exc}", file=sys.stderr)
            finally:
                shutil.rmtree(folder)


def stage(target, output, tools, release_json=None, base_apk=None):
    if (release_json is None) != (base_apk is None):
        raise ValueError("Offline verification needs both --release-json and --base-apk")
    if output.exists():
        raise FileExistsError(f"Use a fresh output directory: {output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        if release_json is not None:
            previous, asset = previous_asset(json.loads(release_json.read_text(encoding="utf-8-sig")))
            prepare_base(asset, work, base_apk)
        # All deltas must reconstruct these exact signed bytes.
        files = work / "release"
        files.mkdir()
        signed = files / "signed.apk"
        shutil.copyfile(target, signed)
        target_info = inspect_apk(signed, tools)
        signed = signed.rename(files / f"Aurora-Android-{target_info[0]}.apk")
        if release_json is not None:
            # Keep explicit offline checks strict, including signer and round-trip failures.
            build_delta(previous, base_apk, signed, target_info, tools, work)
        else:
            build_window(baselines(), signed, target_info, tools, work)
        output.mkdir()
        try:
            for artifact in files.iterdir():
                artifact.rename(output / artifact.name)
        except OSError:
            shutil.rmtree(output)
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
