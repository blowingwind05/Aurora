# SPDX-License-Identifier: GPL-3.0-only
"""Keep spaces in the checkout path out of windres's preprocessor command."""
import os
import subprocess
import sys


def local_path(arg):
    if os.path.isabs(arg) and os.path.splitdrive(arg)[0].lower() == os.path.splitdrive(os.getcwd())[0].lower():
        return os.path.relpath(arg).replace(os.sep, "/")
    return arg


if __name__ == "__main__":
    sys.exit(subprocess.call([
        "windres.exe", "--preprocessor=gcc.exe", "--preprocessor-arg=-E",
        "--preprocessor-arg=-xc", "--preprocessor-arg=-DRC_INVOKED",
        *(local_path(arg) for arg in sys.argv[1:])
    ]))
