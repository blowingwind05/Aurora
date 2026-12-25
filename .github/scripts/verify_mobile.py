# SPDX-License-Identifier: GPL-3.0-only
"""Offline checks for mobile artifacts collected by prepare-release."""
import os
from pathlib import Path
import plistlib
import re
import runpy
import struct
import zipfile


def verify_android(apk: Path, version: str) -> None:
    """The producing job also binds the verified signer to the restored CI store."""
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    if not sdk:
        raise ValueError("Set ANDROID_HOME or ANDROID_SDK_ROOT")
    root = Path(sdk) / "build-tools"
    versions = sorted((p for p in root.glob("*") if re.fullmatch(r"\d+\.\d+\.\d+", p.name)),
                      key=lambda p: tuple(map(int, p.name.split("."))), reverse=True)
    aapt = "aapt.exe" if os.name == "nt" else "aapt"
    tools = next((p for p in versions if (p / aapt).is_file() and (p / "lib/apksigner.jar").is_file()), None)
    if not tools:
        raise ValueError(f"Missing Android SDK aapt or apksigner under {root}")
    # Share patch staging's package, stable version and single verified signer checks.
    patch = Path(__file__).resolve().parents[2] / "desktop/packaging/New-AndroidPatch.py"
    actual, code, _ = runpy.run_path(str(patch))["inspect_apk"](apk, tools)
    if actual != version or code <= 0:
        raise ValueError(f"Expected Android {version}, got {actual} ({code})")


def _check_unsigned_arm64(stream):
    # ARCHS=arm64 produces a thin Mach-O executable.
    header = stream.read(32)
    if len(header) != 32 or struct.unpack_from("<2I", header) != (0xfeedfacf, 0x0100000c):
        raise ValueError("Expected arm64 Mach-O")
    kind, count, size = struct.unpack_from("<3I", header, 12)
    if kind != 2 or not 0 < count <= size // 8 or size > 1024 * 1024:
        raise ValueError("Invalid Mach-O executable header")
    commands = stream.read(size)
    offset = 0
    for _ in range(count):
        if offset + 8 > len(commands):
            raise ValueError("Truncated Mach-O load commands")
        command, length = struct.unpack_from("<2I", commands, offset)
        if command == 0x1d:  # LC_CODE_SIGNATURE
            raise ValueError("Expected unsigned Aurora executable")
        if length < 8 or length % 8:
            raise ValueError("Invalid Mach-O load command")
        offset += length
    if offset != size or len(commands) != size:
        raise ValueError("Invalid Mach-O load command size")


def verify_ios(ipa: Path, version: str) -> None:
    """Require the unsigned Aurora device build."""
    app = "Payload/Aurora.app/"
    with zipfile.ZipFile(ipa) as archive:
        names = archive.namelist()
        bundles = {n.split("/")[1] for n in names if re.match(r"Payload/[^/]+\.app/", n)}
        if (bundles != {"Aurora.app"} or names.count(app + "Info.plist") != 1
                or names.count(app + "Aurora") != 1 or app + "embedded.mobileprovision" in names
                or any(n.startswith(app + "_CodeSignature/") for n in names)):
            raise ValueError("Expected one unsigned Aurora.app")
        info = plistlib.loads(archive.read(app + "Info.plist"))
        expected = {
            "CFBundleIdentifier": "io.github.blowingwind05.aurora",
            "CFBundleShortVersionString": version,
            "CFBundleExecutable": "Aurora",
            "CFBundlePackageType": "APPL",
            "CFBundleSupportedPlatforms": ["iPhoneOS"],
        }
        for key, value in expected.items():
            if info.get(key) != value:
                raise ValueError(f"Expected iOS {key}={value!r}, got {info.get(key)!r}")
        if not re.fullmatch(r"[1-9][0-9]*", str(info.get("CFBundleVersion"))):
            raise ValueError("Invalid iOS build number")
        with archive.open(app + "Aurora") as stream:
            _check_unsigned_arm64(stream)
        if archive.testzip() is not None:
            raise ValueError("Corrupt IPA")
