#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds AuroraTailnet for iOS (device + simulator), runs SwiftPM C+Swift tests,
# and optionally generates & builds the iOS app via XcodeGen + xcodebuild.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# SwiftPM compiles the repository common-c translation units. Verify the
# linked image too, including Xcode's separate Debug dylib when enabled.
verify_stream_core() {
  local app="$SCRIPT_DIR/DerivedData/Build/Products/${2:-Debug}-$1/Aurora.app"
  local image
  for image in "$app/Aurora" "$app/Aurora.debug.dylib"; do
    if [[ -f "$image" ]] && LC_ALL=C grep -aFq 'x-ss-video[0].chromaSamplingType' "$image"; then
      return 0
    fi
  done
  echo "Missing common-c 4:4:4 SDP negotiation in $app" >&2
  return 1
}

echo "=== [1/3] Running AuroraMobileKit & AuroraCoreC SwiftPM Tests ==="
cd "${SCRIPT_DIR}"
swift test

if command -v pwsh >/dev/null 2>&1 && command -v go >/dev/null 2>&1; then
  echo "=== [2/3] Building AuroraTailnet iOS Static Archives ==="
  pwsh -NoProfile -File "${REPO_ROOT}/mobile/tailnet/Build-MobileTailnet.ps1" \
    -Runtime ios-arm64 -OutputDirectory "${REPO_ROOT}/mobile/obj/tailnet-ios"
  pwsh -NoProfile -File "${REPO_ROOT}/mobile/tailnet/Build-MobileTailnet.ps1" \
    -Runtime ios-sim-arm64 -OutputDirectory "${REPO_ROOT}/mobile/obj/tailnet-ios"

  framework_dir="$(mktemp -d "${REPO_ROOT}/mobile/obj/xcframework.XXXXXX")"
  xcodebuild -create-xcframework \
    -library "${REPO_ROOT}/mobile/obj/tailnet-ios/ios-arm64/libauroratailnet.a" \
    -library "${REPO_ROOT}/mobile/obj/tailnet-ios/ios-sim-arm64/libauroratailnet.a" \
    -output "$framework_dir/AuroraTailnet.xcframework"
  /usr/bin/ditto "$framework_dir/AuroraTailnet.xcframework" "${REPO_ROOT}/mobile/obj/AuroraTailnet.xcframework"
  rm -rf -- "$framework_dir"
fi

if command -v xcodegen >/dev/null 2>&1; then
  echo "=== [3/3] Generating AuroraMobile.xcodeproj and Building for iOS Simulator ==="
  swift "$SCRIPT_DIR/Prepare-AppIcon.swift" "$SCRIPT_DIR/Sources/AuroraMobileKit/Resources/aurora_logo.png" "$REPO_ROOT/mobile/obj/AuroraIcons.xcassets"
  xcodegen generate --spec "${SCRIPT_DIR}/project.yml"
  xcodebuild -project "${SCRIPT_DIR}/AuroraMobile.xcodeproj" \
    -scheme AuroraApp \
    -sdk iphonesimulator \
    -destination 'generic/platform=iOS Simulator' \
    -derivedDataPath "${SCRIPT_DIR}/DerivedData" \
    ARCHS=arm64 ONLY_ACTIVE_ARCH=NO \
    -configuration Debug \
    CODE_SIGNING_ALLOWED=NO \
    build
  verify_stream_core iphonesimulator

  if [[ "${AURORA_IOS_UNSIGNED_DEVICE:-0}" == 1 ]]; then
    xcodebuild -project "${SCRIPT_DIR}/AuroraMobile.xcodeproj" \
      -scheme AuroraApp -sdk iphoneos -destination 'generic/platform=iOS' \
      -derivedDataPath "${SCRIPT_DIR}/DerivedData" -configuration Release \
      ARCHS=arm64 ONLY_ACTIVE_ARCH=NO CODE_SIGNING_ALLOWED=NO build
    verify_stream_core iphoneos Release
  fi

  # A device build is opt-in. Use the signing identity already configured in Xcode.
  if [[ -n "${AURORA_IOS_TEAM_ID:-}" ]]; then
    xcodebuild -project "${SCRIPT_DIR}/AuroraMobile.xcodeproj" \
      -scheme AuroraApp -sdk iphoneos -destination 'generic/platform=iOS' \
      -derivedDataPath "${SCRIPT_DIR}/DerivedData" -configuration Debug \
      CODE_SIGN_STYLE=Automatic DEVELOPMENT_TEAM="$AURORA_IOS_TEAM_ID" \
      -allowProvisioningUpdates build
    verify_stream_core iphoneos
    codesign --verify --strict "${SCRIPT_DIR}/DerivedData/Build/Products/Debug-iphoneos/Aurora.app"
  fi
elif [[ -n "${AURORA_IOS_TEAM_ID:-}" ]]; then
  echo "XcodeGen is required for a signed iOS device build" >&2
  exit 1
fi
