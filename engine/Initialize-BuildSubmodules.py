#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Prepare pinned external dependencies in a disposable desktop build tree."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
PLATFORMS = {
    "third-party/ViGEmClient": "windows",
    "third-party/nvapi": "windows",
    "third-party/TPCircularBuffer": "macos",
}


def initialize(git, source, component, relative, pin):
    target = source / relative
    revision = pin["revision"]
    cache = HERE.parent / ".local/cache/engine" / component / (target.name + ".git")
    command = [git, "-c", "core.longpaths=true", "-c", "core.autocrlf=false",
               "-c", "credential.helper=", "-c", "submodule.recurse=false"]
    local = [*command, "-C", str(target)]
    origin = "origin"
    if cache.is_dir() and subprocess.run(
            [git, "-C", str(cache), "cat-file", "-e", revision + "^{commit}"],
            capture_output=True).returncode == 0:
        origin = str(cache)
    subprocess.run([*command, "init", "--quiet", str(target)], check=True)
    subprocess.run([*local, "remote", "add", "origin", pin["repository"]], check=True)
    subprocess.run([*local, "fetch", "--quiet", "--no-tags", "--depth=1",
                    origin, revision], check=True)
    subprocess.run([*local, "checkout", "--quiet", "--detach", revision], check=True)
    if subprocess.check_output([*local, "rev-parse", "HEAD"], text=True).strip() != revision:
        raise RuntimeError(f"Unexpected revision for {relative}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("component", choices=("moonlight", "sunshine"))
    parser.add_argument("platform", choices=("windows", "macos"))
    parser.add_argument("source", type=Path)
    parser.add_argument("--git", default="git")
    args = parser.parse_args()
    pins = json.loads((HERE / "EngineSources.json").read_text(encoding="utf-8"))[args.component]["dependencies"]
    # Sunshine's Common C must exist before its ENet and nanors checkouts.
    with ThreadPoolExecutor(max_workers=8) as pool:
        jobs = {}
        for relative, pin in sorted(pins.items()):
            if PLATFORMS.get(relative, args.platform) != args.platform:
                continue
            parent = relative.rpartition("/")[0]
            if parent in jobs:
                jobs[parent].result()
            jobs[relative] = pool.submit(initialize, args.git, args.source, args.component, relative, pin)
        for job in jobs.values():
            job.result()


if __name__ == "__main__":
    main()
