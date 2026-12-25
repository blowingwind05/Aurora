# SPDX-License-Identifier: GPL-3.0-only
"""Stage a Sparkle feed and its exact payloads, without publishing anything."""
import argparse
import base64
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

HERE = Path(__file__).resolve().parent
ID = "org.aurora-remote.desktop"
NS = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"
RELEASE = "https://github.com/blowingwind05/Aurora/releases/download/"
WINDOW = 3


def version_tuple(version):
    if not isinstance(version, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("Invalid release version")
    return tuple(map(int, version.split(".")))


def baseline_candidates(manifest, arch, target):
    try:
        data = json.loads(manifest.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        print("Baseline manifest unavailable. Staging full update only.")
        return
    if not isinstance(data, dict) or not isinstance(data.get("releases"), list):
        print("Invalid baseline manifest. Staging full update only.")
        return
    # Older clients reject feeds with multiple deltas, including on the transition release.
    limit = WINDOW if data.get("mac_multi_delta_ready") is True else 1
    ceiling = version_tuple(target)
    for index, release in enumerate(data["releases"][:limit]):
        try:
            if (not isinstance(release, dict) or release["draft"] is not False
                    or release["prerelease"] is not False or not isinstance(release["assets"], list)):
                raise ValueError
            tag = release["tag_name"]
            if not isinstance(tag, str):
                raise ValueError
            version = tag.removeprefix("v")
            number = version_tuple(version)
            if number >= ceiling:
                raise ValueError
            name = f"Aurora-{version}-macOS-{arch}.dmg"
            asset, = [a for a in release["assets"] if isinstance(a, dict) and a.get("name") == name]
            url = RELEASE + tag + "/" + name
            size, digest = asset["size"], asset["digest"]
            if (asset["browser_download_url"] != url or type(size) is not int or not 0 < size <= 2**31
                    or not re.fullmatch(r"sha256:[0-9a-f]{64}", digest)):
                raise ValueError
        except (KeyError, TypeError, ValueError):
            print(f"Skipping unavailable or invalid {arch} baseline #{index + 1}.")
            continue
        ceiling = number
        yield version, url, size, digest


def download_base(work, candidate):
    version, url, size, digest = candidate
    path = work / f"previous-{version}.dmg"
    try:
        subprocess.run(["/usr/bin/curl", "-q", "--fail", "--silent", "--show-error", "--location",
                        "--proto", "=https", "--proto-redir", "=https", "--retry", "2",
                        "--connect-timeout", "10", "--max-time", "120", "--max-filesize", str(size),
                        "--output", path, url], check=True, timeout=300)
        with path.open("rb") as stream:
            if path.stat().st_size != size or "sha256:" + hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                raise ValueError
    except (OSError, ValueError, subprocess.SubprocessError):
        print(f"Skipping {version}: download or checksum failed.")
        return None
    return path


def prepare_bases(manifest, arch, target, work, source, certificate, key):
    candidates = list(baseline_candidates(manifest, arch, target))
    versions = []
    # Keep partial downloads outside Sparkle's scan directory. Mount images serially.
    with ThreadPoolExecutor(max_workers=WINDOW) as pool:
        downloads = [(c[0], pool.submit(download_base, work, c)) for c in candidates]
        for version, future in downloads:
            path = future.result()
            if path is None:
                continue
            try:
                if inspect_archive(path, work / f"old-{version}", arch, certificate, key) != version:
                    raise ValueError
            except (OSError, KeyError, TypeError, ValueError, plistlib.InvalidFileException,
                    subprocess.CalledProcessError) as exc:
                if isinstance(exc, subprocess.CalledProcessError) and exc.cmd[:2] == ["/usr/bin/hdiutil", "detach"]:
                    raise
                print(f"Skipping {version}: signed base verification failed.")
                continue
            path.rename(source / path.name)
            versions.append(version)
    return versions


def release_version(prefix):
    match = re.fullmatch(re.escape(RELEASE) + r"v?([0-9]+\.[0-9]+\.[0-9]+)/", prefix)
    if not match:
        raise ValueError("Expected the Aurora GitHub Release download directory ending in /")
    return match[1]


@contextmanager
def unpack(archive, directory, certificate):
    directory.mkdir()
    if archive.suffix == ".zip":
        subprocess.run(["/usr/bin/ditto", "-x", "-k", archive, directory], check=True)
        yield
        return
    if archive.suffix != ".dmg":
        raise ValueError("Expected a DMG or ZIP")
    requirement = f'=identifier "{ID}.disk-image" and certificate leaf = H"{certificate}"'
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R", requirement, archive], check=True)
    subprocess.run(["/usr/bin/hdiutil", "attach", "-readonly", "-nobrowse", "-noautoopen",
                    "-mountpoint", directory, archive], check=True)
    try:
        yield
    finally:
        subprocess.run(["/usr/bin/hdiutil", "detach", directory], check=True)


def inspect_archive(archive, directory, arch, certificate, key):
    with unpack(archive, directory, certificate):
        return inspect_app(directory, arch, certificate, key)


def inspect_app(directory, arch, certificate, key):
    app = directory / "Aurora.app"
    requirement = f'=identifier "{ID}" and certificate leaf = H"{certificate}"'
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", app], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R", requirement, app], check=True)
    binary = app / "Contents/MacOS/Aurora"
    native = subprocess.check_output(["/usr/bin/lipo", "-archs", binary], text=True).strip()
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    feed = f"https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/macos-{arch}.xml"
    if (native != {"arm64": "arm64", "x64": "x86_64"}[arch] or
            info["SUPublicEDKey"] != key or info["SUFeedURL"] != feed or
            info["CFBundleIdentifier"] != ID or not info["SUVerifyUpdateBeforeExtraction"]):
        raise ValueError(f"Incompatible Sparkle app: {app}")
    version = info["CFBundleVersion"]
    if version != info["CFBundleShortVersionString"] or not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError(f"Expected numeric Aurora version: {version}")
    return version


def checked_deltas(item, prefix, version, previous):
    bases = [previous] if isinstance(previous, str) else (previous or [])
    allowed = set(bases)
    if (len(allowed) != len(bases) or len(bases) > WINDOW or
            any(version_tuple(base) >= version_tuple(version) for base in bases)):
        raise ValueError("Invalid Sparkle bases")
    groups = item.findall(NS + "deltas")
    deltas = item.findall(NS + "deltas/enclosure")
    if len(groups) > 1 or len(deltas) > len(bases):
        raise ValueError("Unexpected delta count")
    names = set()
    for delta in deltas:
        base = delta.get(NS + "deltaFrom")
        url = delta.attrib["url"]
        name = url.removeprefix(prefix)
        if (base not in allowed or not url.startswith(prefix) or
                not re.fullmatch(r"[\w.-]+\.delta", name) or name.casefold() in names):
            raise ValueError("Unexpected delta source or URL")
        allowed.remove(base)
        names.add(name.casefold())
        yield delta, base, name


def delta_name(base, version, arch):
    return f"Aurora-{base}-to-{version}-macOS-{arch}.delta"


def verify_feed(feed, source, prefix, key, current, version, previous):
    item, = ET.parse(feed).findall("./channel/item")
    full, = item.findall("enclosure")
    if (item.findtext(NS + "version") != version or full.get("url") != prefix + current
            or NS + "deltaFrom" in full.attrib):
        raise ValueError("Missing current full update")
    match = re.fullmatch(r"Aurora-" + re.escape(version) + r"-macOS-(arm64|x64)\.(?:dmg|zip)", current)
    if not match or release_version(prefix) != version:
        raise ValueError("Invalid target release")
    arch = match[1]
    enclosures = [(full, current)]
    for delta, base, name in checked_deltas(item, prefix, version, previous):
        if name != delta_name(base, version, arch):
            raise ValueError("Incorrect delta filename")
        enclosures.append((delta, name))
    verifier = Ed25519PublicKey.from_public_bytes(base64.b64decode(key, validate=True))
    files = []
    for enclosure, name in enclosures:
        path = source / name
        if path.is_symlink() or not path.is_file():
            raise ValueError("Invalid enclosure file")
        if path.stat().st_size != int(enclosure.attrib["length"]):
            raise ValueError(f"Incorrect enclosure size: {name}")
        verifier.verify(base64.b64decode(enclosure.attrib[NS + "edSignature"], validate=True),
                        path.read_bytes())
        files.append(path)
    return files


def finalize_feed(feed, source, prefix, arch, version, previous, notes):
    tree = ET.parse(feed)
    item, = tree.findall("./channel/item")
    # GitHub has one flat asset namespace per tag. Sparkle's delta names can collide.
    for delta, base, name in list(checked_deltas(item, prefix, version, previous)):
        target = delta_name(base, version, arch)
        if name != target and (source / target).exists():
            raise ValueError("Delta filename collision")
        (source / name).rename(source / target)
        delta.set("url", prefix + target)
    if notes:
        description = item.find("description")
        if description is None:
            description = ET.SubElement(item, "description")
        description.set(NS + "format", "plain-text")
        description.text = notes
    ET.register_namespace("sparkle", NS[1:-1])
    tree.write(feed, encoding="utf-8", xml_declaration=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=["arm64", "x64"])
    parser.add_argument("archive", type=Path)
    parser.add_argument("prefix", help="Aurora GitHub Release download directory ending in /")
    parser.add_argument("output", type=Path, help="New directory")
    bases = parser.add_mutually_exclusive_group()
    bases.add_argument("--previous", type=Path)
    bases.add_argument("--baselines", type=Path, help="Newest-first release manifest for automatic DMG deltas")
    parser.add_argument("--previous-version", help="Expected version from the previous release tag")
    args = parser.parse_args()
    if args.previous_version and not args.previous:
        parser.error("--previous-version requires --previous")
    certificate = os.environ["AURORA_MAC_SIGNING_CERT_SHA1"]
    secret = os.environ.pop("AURORA_SPARKLE_PRIVATE_KEY").strip()
    target = release_version(args.prefix)
    if not re.fullmatch(r"[A-Fa-f0-9]{40}", certificate) or not secret:
        parser.error("Expected a pinned certificate and Sparkle key")
    if args.archive.suffix not in (".dmg", ".zip"):
        parser.error("Expected a DMG or ZIP")
    key = plistlib.loads((HERE / "Info.plist").read_bytes())["SUPublicEDKey"]
    obj = HERE.parent / "obj"
    obj.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=obj) as tmp:
        work = Path(tmp)
        source = work / "archives"
        tools = work / "tools"
        source.mkdir()
        tools.mkdir()
        current = f"Aurora-{target}-macOS-{args.arch}{args.archive.suffix}"
        shutil.copyfile(args.archive, source / current)
        version = inspect_archive(source / current, work / "new", args.arch, certificate, key)
        if version != target:
            parser.error("Release tag must match the signed app version")
        previous = []
        if args.baselines:
            previous = prepare_bases(args.baselines, args.arch, version, work, source, certificate, key)
        if args.previous:
            old = source / ("previous" + args.previous.suffix)
            shutil.copyfile(args.previous, old)
            base = inspect_archive(old, work / "old", args.arch, certificate, key)
            if args.previous_version and base != args.previous_version:
                parser.error("Previous tag must match the signed base version")
            if version_tuple(base) >= version_tuple(version):
                parser.error("Previous CFBundleVersion must be strictly older")
            previous.append(base)
        subprocess.run(["/bin/bash", HERE / "Install-Mac-Sparkle.sh", "--extract-tools",
                        args.arch, tools], check=True)
        feed = work / f"macos-{args.arch}.xml"
        # Only the new release is advertised. Every delta targets it directly.
        subprocess.run([tools / "bin/generate_appcast", "--ed-key-file", "-",
                        "--download-url-prefix", args.prefix, "--versions", version,
                        "--maximum-deltas", str(max(1, len(previous))), "-o", feed, source],
                       input=secret + "\n", text=True, check=True)
        finalize_feed(feed, source, args.prefix, args.arch, version, previous,
                      os.environ.get("AURORA_SPARKLE_NOTES", "").strip())
        files = verify_feed(feed, source, args.prefix, key, current, version, previous)
        print(f"Verified full update and {len(files) - 1} deltas from {len(previous)} eligible bases.")
        args.output.mkdir(parents=True)
        for path in [feed, *files]:
            shutil.copyfile(path, args.output / path.name)


if __name__ == "__main__":
    main()
