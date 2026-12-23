#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Invoked from AndroidFFmpeg.cmake in a private per-ABI build directory.
set -euo pipefail
export LC_ALL=C
ndk_bin=$1
case "$2" in
    arm64-v8a) arch=aarch64; target=aarch64-linux-android26 ;;
    x86_64) arch=x86_64; target=x86_64-linux-android26 ;;
    *) echo "Unsupported Android FFmpeg ABI: $2" >&2; exit 1 ;;
esac
if [[ "$OSTYPE" == msys* || "$OSTYPE" == cygwin* ]]; then
    export PATH="/usr/bin:$PATH"
    ndk_bin=$(cygpath -u "$ndk_bin")
    export PATH="$PWD/../../tools/usr/bin:$PATH"
fi
export PATH="$ndk_bin:$PATH"
# FFmpeg prohibits whitespace in out-of-tree source paths.
tar -xf "../../ffmpeg-$3.tar.xz" --strip-components=1
./configure --target-os=android --arch="$arch" --enable-cross-compile \
    --cc="clang --target=$target" --cxx="clang++ --target=$target" \
    --ar=llvm-ar --nm=llvm-nm --ranlib=llvm-ranlib --strip=llvm-strip \
    --disable-all --disable-autodetect --disable-doc --disable-debug --disable-network \
    --disable-shared --enable-static --enable-pic --enable-pthreads \
    --enable-avcodec --enable-avutil --enable-decoder=hevc --enable-parser=hevc \
    --disable-x86asm --extra-cflags="-ffunction-sections -fdata-sections -fvisibility=hidden"
for flag in CONFIG_HEVC_DECODER CONFIG_HEVC_PARSER; do
    grep -qx "#define $flag 1" config_components.h
done
grep -qx '#define HAVE_PTHREADS 1' config.h
if [[ "$arch" == aarch64 ]]; then
    grep -qx '#define HAVE_NEON 1' config.h
fi
make -j"$4" libavcodec/libavcodec.a libavutil/libavutil.a
make install-libavcodec-headers install-libavutil-headers INCDIR=public
