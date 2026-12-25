#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pin the Windows x64 player codec stack without replacing SDL, OpenSSL or Opus."""

import argparse
import ctypes
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import urllib.request
import zipfile


DESKTOP = Path(__file__).resolve().parents[1]
CACHE = DESKTOP.parent / ".local/cache/moonlight-deps"
NOTICES = DESKTOP / "licenses/moonlight-v26"
URL = "https://github.com/moonlight-stream/moonlight-qt-deps/releases/download/v26/Windows-x64.zip"
SHA256 = "7fc1af71c1bf1bc04ea2824c19f2f9dadb38c46d0c3a00593809794071d11696"
DLLS = {
    "avcodec-63.dll": "f2e83b2698e59c1ccbe8d3ebf44b42a3a5dda80b4d6a00a5245ca5939c190c62",
    "avutil-61.dll": "9541f30fd31a40c7aeaeb9c6687c45327817b12b77fb33ffdb91f6528e61e250",
    "dav1d.dll": "44ef25bbd391a4e21f33b342ec1def50cb54610f02bebb7b96395096e36d42c2",
}
LICENSES = ("FFmpeg-COPYING.LGPLv2.1", "FFmpeg-LICENSE.md", "dav1d-COPYING", "moonlight-qt-deps-LICENSE")
SOURCE = f"""Moonlight Windows x64 codec dependencies v26
{URL}
SHA-256: {SHA256}
Build recipe and HEVC RExt patch:
https://github.com/moonlight-stream/moonlight-qt-deps/blob/1b4048c49a272a0b2c3b5fbaf95e4529c5017541/build-ffmpeg-windows.sh
https://github.com/moonlight-stream/moonlight-qt-deps/blob/1b4048c49a272a0b2c3b5fbaf95e4529c5017541/patches/ffmpeg_dxva_hevc_rext.patch
FFmpeg (LGPL 2.1 or later): https://github.com/FFmpeg/FFmpeg/tree/74e4393595cf2b5857f0da925c4e0dd74ea306e5
dav1d: https://github.com/videolan/dav1d/tree/6c7bee685677fd997a431302be4fea8ea4017606
"""
CODEC_FILE = re.compile(r"(?:avcodec|avutil|avformat|swscale|dav1d)(?:-[\d.]+)?\.(?:dll|lib|pdb)", re.I)


def checked_archive(data, source):
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError(f"Moonlight v26 archive SHA-256 mismatch: {source}")
    return zipfile.ZipFile(io.BytesIO(data))


def archive():
    local = os.environ.get("AURORA_MOONLIGHT_DEPS_ARCHIVE")
    if local:
        return checked_archive(Path(local).read_bytes(), local)

    cached = CACHE / f"{SHA256}.zip"
    try:
        return checked_archive(cached.read_bytes(), cached)
    except (FileNotFoundError, ValueError):
        pass

    with urllib.request.urlopen(URL, timeout=120) as response:
        data = response.read()
    result = checked_archive(data, URL)
    CACHE.mkdir(parents=True, exist_ok=True)
    output = tempfile.NamedTemporaryFile(dir=CACHE, suffix=".download", delete=False)
    temporary = Path(output.name)
    try:
        with output:
            output.write(data)
        temporary.replace(cached)
    finally:
        temporary.unlink(missing_ok=True)
    return result


def stage(source):
    # Replace complete header trees, never overlay an older ABI's headers.
    root = source / "libs/windows"
    headers, lib = root / "include/x64", root / "lib/x64"
    if (source.is_relative_to((DESKTOP.parent / "engine").resolve()) or
            not (source / "AURORA-SOURCE.txt").is_file() or
            any(p.resolve() != p or not p.is_dir() for p in (headers, lib))):
        raise ValueError("Expected a disposable Prepare-EngineSource.py Windows checkout")
    with archive() as z:
        for name in ("libavcodec", "libavutil", "libavformat", "libswscale"):
            folder = headers / name
            if folder.exists():
                if folder.resolve() != folder:
                    raise ValueError(f"Linked codec directory: {folder}")
                shutil.rmtree(folder)
        for item in lib.iterdir():
            if CODEC_FILE.fullmatch(item.name):
                item.unlink()
        for entry in z.namelist():
            if re.fullmatch(r"include/x64/libav(?:codec|util)/[\w.-]+\.h", entry):
                z.extract(entry, root)
        for name in (*DLLS, "avcodec.lib", "avutil.lib", "dav1d.lib"):
            z.extract("lib/x64/" + name, root)
    for name in ("libavcodec/avcodec.h", "libavutil/avutil.h"):
        if not (headers / name).is_file():
            raise ValueError(f"Missing v26 header: {name}")
    verify_codecs(lib)
    print(f"Staged Moonlight v26 Windows x64 FFmpeg + dav1d from {SHA256}")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_codecs(directory):
    actual = {p.name.lower(): digest(p) for p in directory.glob("*.dll") if CODEC_FILE.fullmatch(p.name)}
    if actual != DLLS:
        raise ValueError(f"Expected only the pinned v26 codec DLLs in {directory}, got {actual}")
    if os.name == "nt":
        # No system-wide FFmpeg, PATH or development SDK fallback.
        codec, util, dav = (ctypes.CDLL(str(directory / name), winmode=0x900) for name in DLLS)
        codec.avcodec_license.restype = dav.dav1d_version.restype = ctypes.c_char_p
        if (codec.avcodec_version() != 0x3F1864 or util.avutil_version() != 0x3D1364 or
                codec.avcodec_license() != b"LGPL version 2.1 or later" or dav.dav1d_version() != b"6c7bee6"):
            raise ValueError("Wrong codec ABI, build or license")


def runtime(directory, seal=False, package=False):
    verify_codecs(directory)
    exe = (directory / "AuroraStream.exe").read_bytes().lower()
    codecs = set(re.findall(rb"(?:avcodec|avutil)-\d+\.dll(?=\0)", exe))
    if codecs != {b"avcodec-63.dll", b"avutil-61.dll"}:
        raise ValueError(f"Unexpected AuroraStream.exe codec imports: {codecs}")
    notice = directory / "licenses/moonlight-v26"
    if seal:
        notice.mkdir(parents=True, exist_ok=True)
        for name in LICENSES:
            shutil.copyfile(NOTICES / name, notice / name)
        (notice / "SOURCE.txt").write_text(SOURCE, encoding="utf-8")
    for name in LICENSES:
        text = (NOTICES / name).read_text(encoding="utf-8")
        if not text.strip() or (notice / name).read_text(encoding="utf-8") != text:
            raise ValueError(f"Missing or changed v26 license: {name}")
    if (notice / "SOURCE.txt").read_text(encoding="utf-8") != SOURCE:
        raise ValueError("Wrong v26 dependency manifest")
    # Record all deployed DLLs, including Qt plugins and the MSVC runtime.
    inventory = {}
    for dll in directory.rglob("*.dll"):
        if CODEC_FILE.fullmatch(dll.name) and dll.parent != directory:
            raise ValueError(f"Shadow codec DLL: {dll}")
        inventory[dll.relative_to(directory).as_posix()] = digest(dll)
    manifest = notice / "runtime-dlls.json"
    if seal:
        manifest.write_text(json.dumps(inventory, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    expected = json.loads(manifest.read_text(encoding="utf-8"))
    if package:
        # Build-NativeDesktop adds Qt's separate OpenSSL 3 pair after sealing.
        root = directory.parents[1]
        verify_codecs(root)
        for dll in directory.glob("*.dll"):
            if not dll.samefile(root / dll.name):
                raise ValueError(f"Expected app-local hard link for {dll.name}")
        for name in ("libcrypto-3-x64.dll", "libssl-3-x64.dll"):
            if name in inventory and name not in expected:
                expected[name] = inventory[name]
    if expected != inventory:
        changed = sorted(k for k in expected.keys() | inventory.keys() if expected.get(k) != inventory.get(k))
        raise ValueError(f"Streamer DLL inventory mismatch: {changed}")
    print(f"Verified Windows x64 Moonlight v26 codecs, licenses and {len(inventory)} DLLs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("stage", "seal", "verify", "package"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        path = args.directory.resolve(strict=True)
        if args.action == "stage":
            stage(path)
        elif args.action == "package":
            runtime(path / "Components/Stream", package=True)
        else:
            runtime(path, args.action == "seal")
    except (ValueError, OSError, zipfile.BadZipFile, KeyError) as error:
        sys.exit(str(error))
