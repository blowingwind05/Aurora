#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Prepare pinned external dependencies in a disposable desktop build tree."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
PLATFORMS = {
    "third-party/ViGEmClient": "windows",
    "third-party/nvapi": "windows",
    "third-party/TPCircularBuffer": "macos",
}


@contextmanager
def cache_lock(cache):
    # Closing the handle releases the lock, including after an interrupted build.
    cache.parent.mkdir(parents=True, exist_ok=True)
    with cache.with_suffix(".lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt
            lock.seek(0)
            while True:
                try:
                    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except PermissionError:
                    time.sleep(0.2)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def fetch_pinned(command, local, cache, repository, revision):
    fetch = ["fetch", "--quiet", "--no-tags", "--depth=1"]
    prefix = f"{cache.stem}-{revision}-"

    def reuse():
        # Fetch checks that the tree and blobs are available too.
        for path in (*cache.parent.glob(prefix + "*.git"), cache):
            if path.is_dir() and subprocess.run(
                    [*local, *fetch, str(path), revision], stderr=subprocess.PIPE).returncode == 0:
                return True
        return False

    if reuse():
        return
    fetched = False
    try:
        with cache_lock(cache):
            if reuse():  # Another build may have finished while we waited.
                return
            with tempfile.TemporaryDirectory(dir=cache.parent) as tmp:
                bare = Path(tmp) / "repo.git"
                subprocess.run([*command, "init", "--quiet", "--bare", str(bare)], check=True)
                subprocess.run([*command, "-C", str(bare), *fetch, repository,
                                revision + ":refs/heads/pinned"], check=True)
                subprocess.run([*local, *fetch, str(bare), revision], check=True)
                fetched = True
                # Publish atomically, leaving existing mirrors untouched.
                dest = cache
                if cache.exists() or cache.is_symlink():
                    dest = cache.with_name(prefix + Path(tmp).name + ".git")
                bare.rename(dest)
    except OSError:
        if not fetched:  # Read-only cache.
            subprocess.run([*local, *fetch, "origin", revision], check=True)


def initialize(git, source, component, relative, pin):
    target = source / relative
    revision = pin["revision"].lower()
    if not re.fullmatch("[0-9a-f]{40}", revision):
        raise ValueError(f"Invalid pinned revision for {relative}: {revision}")
    cache = HERE.parent / ".local/cache/engine" / component / (target.name + ".git")
    command = [git, "-c", "core.longpaths=true", "-c", "core.autocrlf=false",
               "-c", "credential.helper=", "-c", "submodule.recurse=false"]
    local = [*command, "-C", str(target)]
    subprocess.run([*command, "init", "--quiet", str(target)], check=True)
    subprocess.run([*local, "remote", "add", "origin", pin["repository"]], check=True)
    fetch_pinned(command, local, cache, pin["repository"], revision)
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
