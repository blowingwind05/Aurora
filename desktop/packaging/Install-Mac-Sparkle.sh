#!/usr/bin/env bash
set -euo pipefail

app="${1:?Pass the staged Aurora.app}"
architecture="${2:?Pass arm64 or x64}"
case "$architecture" in
    arm64) native_arch=arm64 ;;
    x64) native_arch=x86_64 ;;
    *) echo 'Expected arm64 or x64.' >&2; exit 1 ;;
esac

# Use the official universal binary, pinned to its release asset SHA-256.
version=2.11.0
sha256=34940e60a4f8a0b1c3bcbb8a6ecc15a0708b55d0b667e9a3bfc732df354bb89e
cache="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/obj/sparkle"
mkdir -p "$cache"
archive="$cache/Sparkle-$version.tar.xz"
work="$(mktemp -d "$cache/aurora-sparkle.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
verify_archive() {
    [[ -f "$1" && "$(shasum -a 256 "$1" | cut -d ' ' -f 1)" == "$sha256" ]]
}
if ! verify_archive "$archive"; then
    curl --fail --silent --show-error --location --retry 2 \
        "https://github.com/sparkle-project/Sparkle/releases/download/$version/Sparkle-$version.tar.xz" \
        -o "$work/Sparkle.tar.xz"
    verify_archive "$work/Sparkle.tar.xz" || { echo 'Sparkle archive checksum mismatch.' >&2; exit 1; }
    mv -f "$work/Sparkle.tar.xz" "$archive"
fi
if [[ "$app" == --extract-tools ]]; then
    # Use the very same verified distribution for release engineering.
    tar -xJf "$archive" -C "${3:?Pass an empty tools directory}"
    exit 0
fi
tar -xJf "$archive" -C "$work" ./Sparkle.framework ./LICENSE
framework="$app/Contents/Frameworks/Sparkle.framework"
test ! -e "$framework"
/usr/bin/lipo "$work/Sparkle.framework/Sparkle" -verify_arch "$native_arch"
mkdir -p "$app/Contents/Frameworks" "$app/Contents/Resources/ThirdParty/Sparkle"
/usr/bin/ditto "$work/Sparkle.framework" "$framework"
cp "$work/LICENSE" "$app/Contents/Resources/ThirdParty/Sparkle/LICENSE"
/usr/libexec/PlistBuddy -c "Add :SUFeedURL string https://raw.githubusercontent.com/blowingwind05/Aurora/main/docs/updates/macos-$architecture.xml" "$app/Contents/Info.plist"
