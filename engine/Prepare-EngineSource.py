#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Assemble a local Aurora engine build tree and record its source provenance."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
REPOSITORY = HERE.parent
METADATA = HERE / "EngineSources.json"


COMPONENTS = {
    "moonlight": "engine/moonlight-aurora",
    "sunshine": "engine/sunshine-aurora",
    "common": "shared/moonlight-common-c",
}
REPO_URL = "https://github.com/blowingwind05/Aurora.git"


def source_tree(component, git):
    """Identify the local sources, including edits made between commits."""
    relative = COMPONENTS[component]
    command = [git, "-C", str(REPOSITORY)]
    if not subprocess.check_output([*command, "status", "--porcelain", "--", relative]):
        return subprocess.check_output([*command, "rev-parse", "HEAD:" + relative], text=True).strip()
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / "index"))
        staged = subprocess.check_output([*command, "ls-files", "--stage", "-z", "--", relative])
        subprocess.run([*command, "update-index", "-z", "--index-info"], input=staged, env=env, check=True)
        subprocess.run([*command, "-c", "core.safecrlf=false", "add", "-A", "--", relative], env=env, check=True)
        return subprocess.check_output([*command, "write-tree", "--prefix=" + relative + "/"],
                                       env=env, text=True).strip()


def source_fields(component, git):
    fields = {"Repository": REPO_URL, "Revision": source_tree(component, git)}
    if component == "moonlight":
        fields["Common C repository"] = REPO_URL
        fields["Common C revision"] = source_tree("common", git)
    return fields


def copy_sources(component, target, git):
    base = REPOSITORY / COMPONENTS[component]
    paths = subprocess.check_output(
        [git, "-C", str(base), "ls-files", "-z", "--cached", "--others", "--exclude-standard"])
    for name in paths.decode("utf-8").split("\0"):
        if name and (base / name).is_file():
            dest = target / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(base / name, dest)


def stage_runtime(component, source):
    """Assemble Aurora's modules in the disposable qmake/CMake source tree."""
    runtime = REPOSITORY / "desktop/runtime"
    if component == "moonlight":
        base = runtime / "stream"
        platform = "desktop/app/src/platform"
        (source / platform).mkdir(parents=True, exist_ok=True)
        for name in ("DirectNetwork.h", "DirectNetwork.cpp", "DirectHttp.h"):
            shutil.copyfile(REPOSITORY / platform / name, source / platform / name)
        project = source / "moonlight-common-c"
        project.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(base / "moonlight-common-c.pro", project / "moonlight-common-c.pro")
        groups = (
            ("backend", "app/backend", "aurora-*.h"),
            ("cli", "app/cli", "aurora-*"),
            ("session", "app/streaming", "aurora*"),
            ("session/tests", "app/streaming/tests", "aurora-*.cpp"),
            ("tests", "tests", "aurora-*.cpp"),
        )
    else:
        base = runtime / "host"
        groups = (
            (".", "src", "aurora_*"),
            ("platform", "src/platform", "aurora_*"),
            ("platform/windows", "src/platform/windows", "aurora_*"),
            ("platform/macos", "src/platform/macos", "aurora_*"),
            ("tests/scripts", "tests/scripts", "aurora_*"),
            ("tests/unit", "tests/unit", "test_aurora_*"),
        )
    for folder, target, pattern in groups:
        for path in (base / folder).glob(pattern):
            # The host's local forwarding header is replaced by the shared wire header.
            if path.suffix not in {".h", ".cpp", ".mm"} or path.name == "aurora_ws.h":
                continue
            directory = source / target
            directory.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, directory / path.name)


def checkout(component, platform, source, git):
    metadata = json.loads(METADATA.read_text(encoding="utf-8"))[component]
    fields = source_fields(component, git)
    fields["Aurora commit"] = subprocess.check_output(
        [git, "-C", str(REPOSITORY), "rev-parse", "HEAD"], text=True).strip()
    source.mkdir(parents=True)
    subprocess.run([sys.executable, str(HERE / "Initialize-BuildSubmodules.py"),
                    component, platform, str(source), "--git", git],
                   env=dict(os.environ, GIT_TERMINAL_PROMPT="0"), check=True)
    # The host's libvirtualhid files overlay the official checkout at the same paths.
    copy_sources(component, source, git)
    if component == "moonlight":
        copy_sources("common", source / COMPONENTS["common"], git)
    stage_runtime(component, source)
    dependencies = [f"{path}: {pin['revision']}" for path, pin in metadata["dependencies"].items()
                    if (source / path / ".git").exists()]
    (source / "AURORA-SOURCE.txt").write_text("\n".join([
        *(f"{key}: {value}" for key, value in fields.items()),
        f"Upstream repository: {metadata['upstreamRepository']}",
        f"Upstream release: {metadata['upstreamRelease']}",
        f"Upstream revision: {metadata['upstreamRevision']}",
        "", "Dependencies:", *dependencies, "",
    ]), encoding="utf-8")


def publish_index(index, source):
    if not (source / "AURORA-SOURCE.txt").is_file():
        raise RuntimeError(f"Cannot publish an unprepared engine source tree: {source}")
    index.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=index, encoding="utf-8", delete=False) as stream:
        pointer = Path(stream.name)
        stream.write(f"{source}\n")
    try:
        os.replace(pointer, index / "latest-source.txt")
    finally:
        pointer.unlink(missing_ok=True)
    print(f"Aurora upstream source: {source}")


def verify_manifest(component, manifest, git):
    lines = manifest.read_text(encoding="utf-8").splitlines()
    fields = source_fields(component, git)
    for key, value in fields.items():
        if [line for line in lines if line.startswith(key + ": ")] != [f"{key}: {value}"]:
            raise RuntimeError(f"{manifest}: expected exactly one {key}: {value}")
    print(f"{component}: verified {fields['Revision']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    prepare = actions.add_parser("checkout")
    prepare.add_argument("component", choices=("moonlight", "sunshine"))
    prepare.add_argument("platform", choices=("windows", "macos"))
    prepare.add_argument("source", type=Path)
    prepare.add_argument("--git", default="git")
    index = actions.add_parser("index")
    index.add_argument("index", type=Path)
    index.add_argument("source", type=Path)
    verify = actions.add_parser("verify", help="Verify a deployed engine's source manifest against the source tree")
    verify.add_argument("component", choices=("moonlight", "sunshine"))
    verify.add_argument("manifest", type=Path)
    verify.add_argument("--git", default="git")
    args = parser.parse_args()

    if args.action == "checkout":
        checkout(args.component, args.platform, args.source.resolve(), args.git)
    elif args.action == "index":
        publish_index(args.index.resolve(), args.source.resolve(strict=True))
    else:
        verify_manifest(args.component, args.manifest, args.git)


if __name__ == "__main__":
    main()
