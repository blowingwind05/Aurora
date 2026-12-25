#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Smoke-test build argument routing without Gradle, Xcode, signing or network.
set -euo pipefail
cd "$(dirname "$0")"
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
cp Build-iOS.sh "$tmp/"
cd "$tmp"
export PATH=/usr/bin:/bin
export AURORA_IOS_UNSIGNED_DEVICE=1 AURORA_IOS_TEAM_ID=TEST

# Source in a subshell with stubs. Never invoke the real Go or signing tools.
exercise() (
  command() {
    if [[ "$*" == "-v pwsh" ]]; then return 1; fi
    builtin command "$@"
  }
  swift() {
    if [[ "$*" == "test --help" ]]; then echo "$flags"; return; fi
    echo "swift $*"
    if [[ "$1" == test ]]; then return 0; fi
  }
  xcodegen() { :; }
  xcodebuild() {
    if [[ "$1" == -version ]]; then echo "Xcode $major_version"; return; fi
    echo "xcodebuild $*"
    local config=Debug-iphonesimulator
    if [[ "$*" == *iphoneos* ]]; then
      config=Debug-iphoneos
      if [[ "$*" == *Release* ]]; then config=Release-iphoneos; fi
    fi
    local app="DerivedData/Build/Products/$config/Aurora.app"
    mkdir -p "$app"
    echo 'x-ss-video[0].chromaSamplingType' > "$app/Aurora"
  }
  codesign() { echo "codesign $*"; }
  source ./Build-iOS.sh
)

unset AURORA_APPLE_CACHE
flags='' major_version=16.4
exercise > local.log
grep -qx 'swift test' local.log
if grep -q CACHE local.log; then exit 1; fi

export AURORA_APPLE_CACHE="$tmp/cache with spaces"
exercise > old.log
grep -q 'swift test --cache-path .*dependencies' old.log
grep -q 'MODULE_CACHE_DIR=.*modules-iphonesimulator' old.log
if grep -Eq 'COMPILATION_CACHE|--enable-build-caching' old.log; then exit 1; fi

flags='--enable-build-caching --build-cache-path' major_version=26.1
exercise > new.log
grep -q -- '--enable-build-caching --build-cache-path .*swiftpm' new.log
for sdk in iphonesimulator iphoneos; do
  grep -q "xcodebuild -sdk $sdk .*ARCHS=arm64 .*CODE_SIGNING_ALLOWED=NO .*COMPILATION_CACHE_ENABLE_CACHING=YES COMPILATION_CACHE_CAS_PATH=.*/cas-$sdk build" new.log
done
grep -q 'CODE_SIGN_STYLE=Automatic DEVELOPMENT_TEAM=TEST -allowProvisioningUpdates build$' new.log
grep -q '^codesign --verify --strict' new.log
echo "iOS cache routing passed"
