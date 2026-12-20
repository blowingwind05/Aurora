#!/usr/bin/env bash
set -euo pipefail

app="${1:?Pass the staged Aurora.app}"
contents="$app/Contents"
identity="${AURORA_MAC_SIGNING_CERT_SHA1:-}"
keychain="${AURORA_MAC_SIGNING_KEYCHAIN:-}"
sign=(/usr/bin/codesign --force --preserve-metadata=entitlements)
if [[ -n "$identity" ]]; then
    [[ "$identity" =~ ^[0-9a-fA-F]{40}$ ]] || {
        echo 'AURORA_MAC_SIGNING_CERT_SHA1 must be the certificate SHA-1 fingerprint (40 hex characters).' >&2
        exit 1
    }
    sign+=(--sign "$identity" --timestamp=none)
    if [[ -n "$keychain" ]]; then
        [[ -f "$keychain" ]] || { echo 'The selected signing keychain does not exist.' >&2; exit 1; }
        sign+=(--keychain "$keychain")
    fi
elif [[ -n "$keychain" ]]; then
    echo 'A signing keychain requires a pinned certificate fingerprint.' >&2
    exit 1
else
    sign+=(--sign -)
fi

sign_libraries() {
    for directory in "$@"; do
        if [[ -d "$directory" ]]; then
            /usr/bin/find "$directory" -type f -name '*.dylib' -exec "${sign[@]}" '{}' '+'
        fi
    done
}

# Sign dependencies before their containing framework or app.
sign_libraries "$contents/Frameworks" "$contents/PlugIns" "$contents/Resources/qml"
sparkle="$contents/Frameworks/Sparkle.framework/Versions/Current"
if [[ -d "$sparkle" ]]; then
    # Sparkle contains separately launched binaries and nested XPC services.
    "${sign[@]}" "$sparkle/Autoupdate"
    /usr/bin/find "$sparkle/" -depth -type d \( -name '*.app' -o -name '*.xpc' \) -exec "${sign[@]}" '{}' '+'
fi
if [[ -d "$contents/Frameworks" ]]; then
    /usr/bin/find "$contents/Frameworks" -depth -type d -name '*.framework' -exec "${sign[@]}" '{}' '+'
fi

tailnet="$contents/MacOS/AuroraTailnet"
if [[ -f "$tailnet" ]]; then
    chmod +x "$tailnet"
    "${sign[@]}" "$tailnet"
    hash="$(shasum -a 256 "$tailnet" | cut -d ' ' -f 1)"
    provenance="$contents/Resources/Tailscale/licenses/SOURCE.txt"
    /usr/bin/sed -i '' -E "s/^SHA-256: [[:xdigit:]]{64}$/SHA-256: $hash/" "$provenance"
    grep -Fxi "SHA-256: $hash" "$provenance" >/dev/null
fi

stream="$contents/MacOS/AuroraStream"
if [[ -f "$stream" ]]; then
    "${sign[@]}" "$stream"
fi

host="$contents/Helpers/AuroraHost.app"
if [[ -d "$host" && -n "$identity" ]]; then
    sign_libraries "$host/Contents/Frameworks"
    "${sign[@]}" "$host"
    /usr/bin/codesign --verify --strict \
        -R "=identifier \"org.aurora-remote.desktop.host\" and certificate leaf = H\"$identity\"" "$host"
fi

"${sign[@]}" "$app"
/usr/bin/codesign --verify --deep --strict "$app"
if [[ -n "$identity" ]]; then
    /usr/bin/codesign --verify --strict \
        -R "=identifier \"org.aurora-remote.desktop\" and certificate leaf = H\"$identity\"" "$app"
fi
