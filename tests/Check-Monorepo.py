#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline monorepo checks. Run from a normal checkout without initializing any dependencies."""

import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
COMMON = "shared/moonlight-common-c"
HID = "third-party/libvirtualhid"
HID_REVISION = "53e1a949fc0784af716b782ddfa6c647cafd1f05"
HID_FILES = {
    "LICENSE.md", "docs/windows-driver.md", "src/CMakeLists.txt",
    "LICENSES/LicenseRef-LizardByte-SAL-1.0.md", "LICENSES/MIT.md", "LICENSES/license-map.md",
}
for module in ("windows_backend", "windows_broker_client"):
    HID_FILES.update({
        f"src/platform/windows/{module}.cpp",
        f"tests/fixtures/include/fixtures/{module}_test_hooks.hpp",
        f"tests/fixtures/{module}_test_hooks.cpp",
        f"tests/unit/test_{module}.cpp",
    })
PREPARE = "engine/Prepare-EngineSource.py"
FORK = re.compile(r"blowingwind05/(?:moonlight(?:-common-c)?|sunshine|libvirtualhid)-aurora\b", re.I)
errors = []


def check(condition, message):
    if not condition:
        errors.append(message)


def read(path):
    return (ROOT / path).read_text(encoding="utf-8-sig")


def check_sources():
    # A populated submodule passes is_file(), so inspect the parent index too.
    entries = subprocess.check_output(["git", "ls-files", "--stage", "-z"], cwd=ROOT)
    files = set()
    for entry in entries.split(b"\0")[:-1]:
        metadata, name = entry.decode().split("\t", 1)
        mode, _, stage = metadata.split()
        check(mode != "160000", f"Gitlink still present: {name}")
        if mode in ("100644", "100755") and stage == "0":
            files.add(name)
    check(".gitmodules" not in files and not (ROOT / ".gitmodules").exists(),
          "Remove root .gitmodules from the index and working tree")
    for directory, sample in (
        ("engine/moonlight-aurora", "app/main.cpp"),
        ("engine/sunshine-aurora", "src/main.cpp"),
        (COMMON, "src/Limelight.h"),
        (f"{COMMON}/enet", "include/enet/enet.h"),
    ):
        path = f"{directory}/{sample}"
        check(path in files and (ROOT / path).is_file(), f"Expected tracked source: {path}")
        check(not (ROOT / directory / ".git").exists(), f"Nested checkout: {directory}")
    prefix = f"engine/sunshine-aurora/{HID}/"
    overlay = {name[len(prefix):] for name in files if name.startswith(prefix)}
    check(HID_FILES <= overlay, f"libvirtualhid missing {sorted(HID_FILES - overlay)}")
    check(not (ROOT / prefix / ".git").exists(), "Nested libvirtualhid checkout")
    check(all((ROOT / prefix / name).is_file() for name in HID_FILES), "Incomplete libvirtualhid overlay")
    return files


def check_mobile(files):
    cmake = read("mobile/core/CMakeLists.txt")
    swift = read("mobile/ios/Package.swift")
    check(f"/../../{COMMON}" in cmake and "${MOONLIGHT_COMMON_DIR}/enet" in cmake,
          "Mobile CMake must use the shared Common C and ENet paths")
    check(COMMON in swift and "/enet/include" in swift, "Missing SwiftPM shared header paths")
    android = {("enet/" if var == "ENET_DIR" else "") + path for var, path in
               re.findall(r'"\${(ENET_DIR|MOONLIGHT_COMMON_DIR)}/([^"]+\.c)"', cmake)}
    ios = set()
    for unit in (ROOT / "mobile/ios/Sources/AuroraCoreC/tu").glob("tu_*.c"):
        for include in re.findall(r'^\s*#include\s+"([^"]+\.c)"', read(unit), re.M):
            target = (unit.parent / include).resolve()
            if target.is_relative_to(ROOT / COMMON):
                ios.add(target.relative_to(ROOT / COMMON).as_posix())
    check({"src/Connection.c", "enet/protocol.c"} <= android, "Missing mobile streaming sources")
    check(android == ios, f"Mobile source mismatch: Android only {sorted(android-ios)}, "
          f"iOS only {sorted(ios-android)}")
    sources = {f"{COMMON}/{source}" for source in android | ios}
    for path in sorted(sources):
        check((ROOT / path).is_file(), f"Missing mobile source: {path}")
    check(sources <= files, f"Mobile sources missing from Git index: {len(sources - files)}")


def check_locks():
    config = json.loads(read("engine/EngineSources.json"))
    for component, required in {
        "moonlight": {"app/SDL_GameControllerDB", "h264bitstream/h264bitstream",
                      "libs", "soundio/libsoundio"},
        "sunshine": {"third-party/" + name for name in (
            "Simple-Web-Server", "build-deps", "libdisplaydevice", "lizardbyte-common",
            "moonlight-common-c", "moonlight-common-c/enet", "moonlight-common-c/nanors", "ViGEmClient", "nvapi", "TPCircularBuffer")},
    }.items():
        data = config[component]
        check(all(data.get(k) for k in ("upstreamRepository", "upstreamRelease", "upstreamRevision")),
              f"{component}: missing upstream metadata")
        deps = data.get("dependencies")
        if not isinstance(deps, dict):
            errors.append(f"{component}: expected dependencies keyed by relative path")
            continue
        check(required <= deps.keys(), f"{component}: missing locks {sorted(required - deps.keys())}")
        if component == "sunshine":
            hid = deps.get(HID, {})
            check(isinstance(hid, dict) and hid.get("revision") == HID_REVISION and
                  re.fullmatch(r"https://github\.com/LizardByte/libvirtualhid(?:\.git)?",
                               hid.get("repository", ""), re.I),
                  "libvirtualhid must use the official LizardByte baseline at 53e1a949")
        for path, lock in deps.items():
            parts = PurePosixPath(path).parts
            check(parts and not path.startswith("/") and ".." not in parts and
                  "\\" not in path and ":" not in path and
                  not path.startswith(("shared/", "enet/")) and path != "enet",
                  f"{component}: unexpected dependency path {path}")
            check(isinstance(lock, dict) and lock.get("repository") and
                  not FORK.search(lock["repository"]) and
                  re.fullmatch("[0-9a-fA-F]{40}", lock.get("revision", "")),
                  f"{component}: invalid dependency lock for {path}")


def check_build():
    workflows = ROOT / ".github/workflows"
    scripts = list(workflows.glob("*.y*ml")) + [ROOT / PREPARE, ROOT / "engine/Initialize-BuildSubmodules.py"]
    scripts.extend(p for p in (ROOT / "desktop/packaging").rglob("*") if p.suffix in {".py", ".sh", ".ps1"})
    obsolete = re.compile(r"\.gitmodules\b|--origin\b|\bgit\s+submodule\b|['\"]submodule['\"]|"
                          r"\bsubmodules:\s*['\"]?(?:recursive|true)", re.I)
    for script in scripts:
        for number, line in enumerate(read(script).splitlines(), 1):
            if obsolete.search(line) or FORK.search(line):
                errors.append(f"{script.relative_to(ROOT)}:{number}: obsolete checkout reference")
    for name in ("build-mobile.yml", "build-macos.yml"):
        workflow = read(workflows / name)
        check("shared/**" in workflow or f"{COMMON}/**" in workflow,
              f"{name}: changes inside Common C and ENet must trigger CI")
    for action in ("checkout", "verify", "index"):
        subprocess.run([sys.executable, "-B", PREPARE, action, "--help"], cwd=ROOT,
                       check=True, stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    check_mobile(check_sources())
    check_locks()
    check_build()
    if errors:
        sys.exit("\n".join(errors))
    print("Aurora monorepo checks passed")
