# SPDX-License-Identifier: GPL-3.0-only
"""Check the shared app bundle before signing it for both ZIP and DMG."""
import plistlib
import subprocess
import sys
from pathlib import Path


def verify(app: Path) -> None:
    contents = app / "Contents"
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    if (info.get("CFBundleDevelopmentRegion") != "zh-Hans"
            or info.get("CFBundleLocalizations") != ["zh-Hans"]
            or info.get("CFBundleAllowMixedLocalizations") is not False):
        raise ValueError("Aurora and its frameworks must use Simplified Chinese")

    # Sparkle 2.11 ships the legacy directory name. plutil accepts both
    # compiled binary tables and source-format .strings files.
    table = contents / "Frameworks/Sparkle.framework/Resources/zh_CN.lproj/Sparkle.strings"
    strings = plistlib.loads(subprocess.check_output(
        ["/usr/bin/plutil", "-convert", "xml1", "-o", "-", table]))
    for key, label in {
        "Install Update": "安装更新",
        "Remind Me Later": "稍后提醒我",
        "Skip This Version": "跳过这个版本",
    }.items():
        if strings.get(key) != label:
            raise ValueError(f"{table}: expected {key!r} to be {label!r}, got {strings.get(key)!r}")


if __name__ == "__main__":
    verify(Path(sys.argv[1]))
