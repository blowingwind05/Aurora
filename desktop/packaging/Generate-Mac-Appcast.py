# SPDX-License-Identifier: GPL-3.0-only
"""Stage a Sparkle feed and its exact payloads, without publishing anything."""
import argparse
import base64
import os
import plistlib
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from urllib.parse import urlsplit

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

HERE = Path(__file__).resolve().parent
ID = "org.aurora-remote.desktop"
NS = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"


def inspect_archive(archive, directory, arch, certificate, key):
    directory.mkdir()
    subprocess.run(["/usr/bin/ditto", "-x", "-k", archive, directory], check=True)
    app = directory / "Aurora.app"
    requirement = f'=identifier "{ID}" and certificate leaf = H"{certificate}"'
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", app], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R", requirement, app], check=True)
    binary = app / "Contents/MacOS/Aurora"
    native = subprocess.check_output(["/usr/bin/lipo", "-archs", binary], text=True).strip()
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    feed = f"https://raw.githubusercontent.com/blowingwind05/Aurora/main/docs/updates/macos-{arch}.xml"
    if (native != {"arm64": "arm64", "x64": "x86_64"}[arch] or
            info["SUPublicEDKey"] != key or info["SUFeedURL"] != feed or
            info["CFBundleIdentifier"] != ID or not info["SUVerifyUpdateBeforeExtraction"]):
        raise ValueError(f"Incompatible Sparkle archive: {archive}")
    version = info["CFBundleVersion"]
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError(f"Expected numeric Aurora version: {version}")
    return version


def verify_feed(feed, source, prefix, key, current, version, previous):
    item, = ET.parse(feed).findall("./channel/item")
    full, = item.findall("enclosure")
    if item.findtext(NS + "version") != version or full.get("url") != prefix + current:
        raise ValueError("Missing current full ZIP fallback")
    deltas = item.findall(NS + "deltas/enclosure")
    if len(deltas) > 1 or (deltas and not previous):
        raise ValueError("Unexpected delta")
    verifier = Ed25519PublicKey.from_public_bytes(base64.b64decode(key, validate=True))
    files = []
    for enclosure in [full, *deltas]:
        url = enclosure.attrib["url"]
        name = url.removeprefix(prefix)
        if enclosure is not full and (
                not url.startswith(prefix) or not re.fullmatch(r"[\w.-]+\.delta", name)
                or enclosure.get(NS + "deltaFrom") != previous):
            raise ValueError("Unexpected delta source or URL")
        path = source / name
        if path.stat().st_size != int(enclosure.attrib["length"]):
            raise ValueError(f"Incorrect enclosure size: {name}")
        verifier.verify(base64.b64decode(enclosure.attrib[NS + "edSignature"], validate=True),
                        path.read_bytes())
        files.append(path)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch", choices=["arm64", "x64"])
    parser.add_argument("archive", type=Path)
    parser.add_argument("prefix", help="HTTPS asset directory ending in /")
    parser.add_argument("output", type=Path, help="New directory")
    parser.add_argument("--previous", type=Path)
    args = parser.parse_args()
    certificate = os.environ["AURORA_MAC_SIGNING_CERT_SHA1"]
    secret = os.environ.pop("AURORA_SPARKLE_PRIVATE_KEY").strip()
    url = urlsplit(args.prefix)
    if (not re.fullmatch(r"[A-Fa-f0-9]{40}", certificate) or not secret or
            url.scheme != "https" or not url.hostname or url.username is not None or
            url.query or url.fragment or not args.prefix.endswith("/")):
        parser.error("Expected a pinned certificate, Sparkle key and HTTPS directory")
    key = plistlib.loads((HERE / "Info.plist").read_bytes())["SUPublicEDKey"]
    obj = HERE.parent / "obj"
    obj.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=obj) as tmp:
        work = Path(tmp)
        source = work / "archives"
        tools = work / "tools"
        source.mkdir()
        tools.mkdir()
        current = f"Aurora-macOS-{args.arch}-integrated.zip"
        shutil.copyfile(args.archive, source / current)
        version = inspect_archive(source / current, work / "new", args.arch, certificate, key)
        previous = None
        if args.previous:
            old = source / "previous.zip"
            shutil.copyfile(args.previous, old)
            previous = inspect_archive(old, work / "old", args.arch, certificate, key)
            if tuple(map(int, previous.split("."))) >= tuple(map(int, version.split("."))):
                parser.error("Previous CFBundleVersion must be strictly older")
        subprocess.run(["/bin/bash", HERE / "Install-Mac-Sparkle.sh", "--extract-tools",
                        args.arch, tools], check=True)
        feed = work / f"macos-{args.arch}.xml"
        # Keep both archives in the input directory but advertise only the new release.
        subprocess.run([tools / "bin/generate_appcast", "--ed-key-file", "-",
                        "--download-url-prefix", args.prefix, "--versions", version,
                        "--maximum-deltas", "1", "-o", feed, source],
                       input=secret + "\n", text=True, check=True)
        notes = os.environ.get("AURORA_SPARKLE_NOTES", "").strip()
        if notes:
            tree = ET.parse(feed)
            item, = tree.findall("./channel/item")
            description = item.find("description")
            if description is None:
                description = ET.SubElement(item, "description")
            description.set(NS + "format", "plain-text")
            description.text = notes
            ET.register_namespace("sparkle", NS[1:-1])
            tree.write(feed, encoding="utf-8", xml_declaration=True)
        files = verify_feed(feed, source, args.prefix, key, current, version, previous)
        if previous and len(files) == 1:
            print("Sparkle omitted the delta. Shipping the verified full ZIP only.")
        args.output.mkdir(parents=True)
        for path in [feed, *files]:
            shutil.copyfile(path, args.output / path.name)


if __name__ == "__main__":
    main()
