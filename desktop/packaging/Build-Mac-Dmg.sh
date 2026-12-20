#!/usr/bin/env bash
set -euo pipefail

app="${1:?Pass the signed Aurora.app}"
dmg="${2:?Pass the output .dmg path}"
identity="${AURORA_MAC_SIGNING_CERT_SHA1:-}"
keychain="${AURORA_MAC_SIGNING_KEYCHAIN:-}"

[[ ! -e "$dmg" ]] || { echo 'The disk image output already exists.' >&2; exit 1; }
/usr/bin/codesign --verify --deep --strict "$app"
if [[ -n "$identity" ]]; then
    [[ "$identity" =~ ^[0-9a-fA-F]{40}$ ]] || { echo 'Invalid signing certificate fingerprint.' >&2; exit 1; }
    /usr/bin/codesign --verify --strict \
        -R "=identifier \"org.aurora-remote.desktop\" and certificate leaf = H\"$identity\"" "$app"
elif [[ -n "$keychain" ]]; then
    echo 'A signing keychain requires a pinned certificate fingerprint.' >&2
    exit 1
fi

work="$(mktemp -d "${TMPDIR:-/tmp}/aurora-dmg.XXXXXXXX")"
mounted=false
cleanup() {
    if "$mounted"; then
        /usr/bin/hdiutil detach "$work/mounted" >/dev/null || /usr/bin/hdiutil detach -force "$work/mounted" >/dev/null
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
mkdir "$work/contents" "$work/mounted"
/usr/bin/ditto "$app" "$work/contents/Aurora.app"
ln -s /Applications "$work/contents/Applications"

/usr/bin/hdiutil create -volname Aurora -fs HFS+ -format UDZO -srcfolder "$work/contents" "$dmg"
if [[ -n "$identity" ]]; then
    sign=(/usr/bin/codesign --sign "$identity" --timestamp=none --identifier org.aurora-remote.desktop.disk-image)
    if [[ -n "$keychain" ]]; then
        [[ -f "$keychain" ]] || { echo 'The selected signing keychain does not exist.' >&2; exit 1; }
        sign+=(--keychain "$keychain")
    fi
    "${sign[@]}" "$dmg"
    /usr/bin/codesign --verify --strict \
        -R "=identifier \"org.aurora-remote.desktop.disk-image\" and certificate leaf = H\"$identity\"" "$dmg"
fi

# Inspect the actual read-only image before publishing it.
/usr/bin/hdiutil verify "$dmg"
/usr/bin/hdiutil attach -readonly -nobrowse -noautoopen -mountpoint "$work/mounted" "$dmg"
mounted=true
test -L "$work/mounted/Applications"
test "$(readlink "$work/mounted/Applications")" = /Applications
/usr/bin/codesign --verify --deep --strict "$work/mounted/Aurora.app"
cmp "$app/Contents/MacOS/Aurora" "$work/mounted/Aurora.app/Contents/MacOS/Aurora"
/usr/bin/hdiutil detach "$work/mounted"
mounted=false
