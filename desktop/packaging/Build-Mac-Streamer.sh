#!/bin/bash
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd -P)"
desktop="$(cd "$here/.." && pwd -P)"
repository="$(cd "$desktop/.." && pwd -P)"
architecture="${1:?Expected arm64 or x64}"
destination="${2:?Expected the destination Aurora.app Contents directory}"
qmake="${3:-qmake}"

[[ "$(uname -s)" == Darwin ]] || { echo 'The Aurora streaming runtime requires a macOS build host.' >&2; exit 1; }
case "$architecture" in
  arm64) native_arch="arm64" ;;
  x64) native_arch="x86_64" ;;
  *) echo 'Expected arm64 or x64.' >&2; exit 1 ;;
esac
[[ -d "$destination/MacOS" && -f "$destination/Info.plist" ]] ||
  { echo 'Prepare the staging Contents directory with Info.plist and MacOS before building.' >&2; exit 1; }
xcrun --sdk macosx --find clang++ > /dev/null
command -v cmake > /dev/null || { echo 'CMake is required to build the Aurora Qt interface.' >&2; exit 1; }
jobs="${AURORA_MACOS_BUILD_JOBS:-$(sysctl -n hw.logicalcpu)}"
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || { echo 'AURORA_MACOS_BUILD_JOBS must be a positive integer.' >&2; exit 1; }

qt_version="$("$qmake" -query QT_VERSION)"
[[ "$qt_version" == 6.* ]] || { echo 'Use qmake from Qt 6 for macOS (upstream uses Qt 6.6).' >&2; exit 1; }
qt_bin="$("$qmake" -query QT_HOST_BINS)"
qt_qml="$("$qmake" -query QT_INSTALL_QML)"
[[ -x "$qt_bin/macdeployqt" ]] || { echo 'The selected Qt must provide macdeployqt.' >&2; exit 1; }

# A fixed path lets CI reuse debug-enabled qmake objects across runners.
if [[ -n "${AURORA_MACOS_WORK_ROOT:-}" ]]; then
  work="$AURORA_MACOS_WORK_ROOT/streamer"
  mkdir -p "$AURORA_MACOS_WORK_ROOT"
  mkdir "$work"
else
  # The upstream qmake project expects source and build paths without spaces.
  work="$(mktemp -d /tmp/aurora-streamer.XXXXXXXX)"
fi
# CMake's generated MOC includes must use the physical path behind macOS /tmp.
work="$(cd "$work" && pwd -P)"
source="$work/moonlight"
build="$work/build"
source_tool="$desktop/../engine/Prepare-EngineSource.py"
source_ready=false
source_index="$desktop/obj/upstream-sources/moonlight/macos-$architecture"

finish_build() {
  local build_status=$?
  if "$source_ready"; then
    local archived="$source_index/$(basename "$work")"
    if ! mkdir -p "$archived" || ! mv "$source" "$archived/source" ||
       ! python3 "$source_tool" index "$source_index" "$archived/source"; then
      printf '%s\n' "Could not publish the Moonlight source index. Check $archived and $work." >&2
      exit 1
    fi
  fi
  rm -rf -- "$work"
  exit "$build_status"
}
trap finish_build EXIT

qt_prefix="$("$qmake" -query QT_INSTALL_PREFIX)"
stage="$build/app/Moonlight.app/Contents"
# macdeployqt rewrites both executables. Never let it modify cached inputs.
cache="${AURORA_MACOS_PREDEPLOY:-}"
notices="$destination/Resources/ThirdParty/Moonlight"
if [[ -n "$cache" && -x "$cache/player/Moonlight.app/Contents/MacOS/Moonlight" ]] &&
   /usr/bin/lipo "$cache/player/Moonlight.app/Contents/MacOS/Moonlight" -verify_arch "$native_arch" &&
   python3 "$source_tool" verify moonlight "$cache/player/notices/SOURCE.txt"; then
  echo 'Reusing tested AuroraStream before Qt deployment'
  mkdir -p "$build/app" "$notices"
  /usr/bin/ditto "$cache/player/Moonlight.app" "$build/app/Moonlight.app"
  /usr/bin/ditto "$cache/player/notices" "$notices"
else
  echo '获取 Moonlight 源码和固定版本的依赖…'
  python3 "$source_tool" checkout moonlight macos "$source"
  entry_sources=("$desktop/runtime/stream"/AuroraStream*)
  cp "${entry_sources[@]}" "$source/app/"
  connection_views="$desktop/runtime/stream/qt-session"
  cp -R "$connection_views" "$source/app/"
  session_control="$desktop/runtime/stream/session-control"
  session_control_sources=("$session_control"/*.cpp "$session_control"/*.h)
  mkdir -p "$source/app/session-control"
  cp "${session_control_sources[@]}" "$source/app/session-control/"
  connection_stage=("$desktop/app/qml/stream/ConnectionStage.qml" "$desktop/app/qml/common/AuroraTheme.qml")
  cp "${connection_stage[@]}" "$source/app/qt-session/"
  bitrate_source="$desktop/runtime/stream/qt-session/QtBitrate.h"
  shared=("$desktop/../shared/protocol" "$desktop/../shared/session")
  mkdir -p "$source/app/shared"
  cp -R "${shared[@]}" "$source/app/shared/"
  cp "$bitrate_source" "$source/app/backend/aurora-bitrate.h"
  client_proof_source="$desktop/../shared/protocol/ClientProof.h"
  cp "$client_proof_source" "$source/app/backend/aurora-client-proof.h"
  cp "$desktop/Assets/Aurora-mac-Dock-77.icns" "$source/app/moonlight.icns"
  source_ready=true

  if [[ "${AURORA_VERIFY_COCOA_TOOLBAR:-0}" == 1 ]]; then
    fixture="$work/cocoa-toolbar"
    cmake -S "$repository/tests/qt-macos-stream-toolbar" -B "$fixture" -DCMAKE_BUILD_TYPE=Release \
      "-DCMAKE_PREFIX_PATH=$qt_prefix" "-DMOONLIGHT_SOURCE=$source"
    cmake --build "$fixture" --config Release --parallel "$jobs"
    ctest --test-dir "$fixture" -C Release --output-on-failure
  fi

  echo '编译极光串流组件…'
  mkdir "$build"
  (
    cd "$build"
    "$qmake" "$source/moonlight-qt.pro" "QMAKE_APPLE_DEVICE_ARCHS=$native_arch" \
      'DEFINES+=AURORA_STREAM_RUNTIME'
    make_args=(-j"$jobs" release)
    if [[ "${AURORA_MACOS_QMAKE_CCACHE:-0}" == 1 ]]; then
      make_args+=("CC=ccache $(xcrun --sdk macosx --find clang)" "CXX=ccache $(xcrun --sdk macosx --find clang++)")
    fi
    make "${make_args[@]}"
  )
  mkdir -p "$notices"
  cp "$source/LICENSE" "$notices/LICENSE"
  cp "${entry_sources[@]}" "$bitrate_source" "$client_proof_source" "$notices/"
  mkdir -p "$notices/shared"
  cp -R "${shared[@]}" "$notices/shared/"
  cp -R "$connection_views" "$notices/"
  mkdir -p "$notices/session-control"
  cp "${session_control_sources[@]}" "$notices/session-control/"
  cp "${connection_stage[@]}" "$notices/qt-session/"
  cp "$source/AURORA-SOURCE.txt" "$notices/SOURCE.txt"
  (
    cd "$source"
    find app/SDL_GameControllerDB h264bitstream/h264bitstream shared/moonlight-common-c \
      soundio/libsoundio libs -type f \
      \( -iname 'license*' -o -iname 'copying*' -o -iname 'notice*' \) -print0 |
      while IFS= read -r -d '' item; do
        mkdir -p "$notices/$(dirname "$item")"
        cp "$item" "$notices/$item"
      done
  )
  for license in "$qt_bin/../LICENSES/"* "$qt_bin/../LICENSE."*; do
    if [[ -f "$license" ]]; then
      mkdir -p "$notices/Qt"
      cp "$license" "$notices/Qt/"
    fi
  done
  if [[ -n "$cache" ]]; then
    mkdir -p "$cache/player"
    /usr/bin/ditto "$build/app/Moonlight.app" "$cache/player/Moonlight.app"
    /usr/bin/ditto "$notices" "$cache/player/notices"
  fi
fi

expected_arch="$(uname -m)"
if [[ -n "$cache" && -x "$cache/launcher/Aurora" ]] &&
   /usr/bin/lipo "$cache/launcher/Aurora" -verify_arch "$native_arch"; then
  echo 'Reusing tested Aurora launcher before Qt deployment'
  /usr/bin/ditto "$cache/launcher/Aurora" "$stage/MacOS/Aurora"
else
  echo '编译 Aurora…'
  min_os="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$destination/Info.plist")"
  aurora_build="$work/aurora"
  cmake -S "$desktop" -B "$aurora_build" -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_PREFIX_PATH=$qt_prefix" "-DCMAKE_OSX_ARCHITECTURES=$native_arch" \
    "-DCMAKE_OSX_DEPLOYMENT_TARGET=$min_os"
  cmake --build "$aurora_build" --config Release --target Aurora --parallel "$jobs"
  /usr/bin/ditto "$aurora_build/bin/Aurora" "$stage/MacOS/Aurora"
  if [[ "$expected_arch" == "$native_arch" ]]; then
    cmake -S "$repository/tests/qt-native-instance" -B "$work/instance-test" -DCMAKE_BUILD_TYPE=Release \
      "-DCMAKE_PREFIX_PATH=$qt_prefix" "-DCMAKE_OSX_ARCHITECTURES=$native_arch"
    cmake --build "$work/instance-test" --config Release --parallel "$jobs"
    (cd "$work/instance-test" && ctest -C Release --output-on-failure)
  fi
  if [[ -n "$cache" ]]; then
    mkdir -p "$cache/launcher"
    /usr/bin/ditto "$stage/MacOS/Aurora" "$cache/launcher/Aurora"
  fi
fi

/usr/bin/lipo "$stage/MacOS/Moonlight" -verify_arch "$native_arch"
/usr/bin/lipo "$stage/MacOS/Aurora" -verify_arch "$native_arch"

# Share the same QML and application asset layout as the Windows package.
ui="$stage/Resources/ui"
python3 "$here/Build-NativeDesktop.py" stage-ui --output "$ui"

"$qt_bin/macdeployqt" "$build/app/Moonlight.app" \
  "-executable=$stage/MacOS/Aurora" "-qmldir=$notices/qt-session" \
  "-qmldir=$ui/desktop/app/qml" "-qmlimport=$qt_qml" -appstore-compliant
if [[ "$expected_arch" == "$native_arch" ]]; then
  [[ "$("$stage/MacOS/Moonlight" --aurora-runtime-info)" == aurora-stream/1 ]] ||
    { echo 'The private Aurora streaming entry point is missing.' >&2; exit 1; }
fi

# Keep @executable_path/../Frameworks and the Qt plug-in paths from macdeployqt.
# The upstream build bundle is a staging directory. Aurora gets only the runtime files.
/usr/bin/ditto "$stage/MacOS/Moonlight" "$destination/MacOS/AuroraStream"
/usr/bin/ditto "$stage/MacOS/Aurora" "$destination/MacOS/Aurora"
for directory in Frameworks PlugIns Resources; do
  if [[ -d "$stage/$directory" ]]; then
    /usr/bin/ditto "$stage/$directory" "$destination/$directory"
  fi
done
if [[ "$expected_arch" == "$native_arch" ]]; then
  /usr/bin/env -u QT_PLUGIN_PATH -u QT_QPA_PLATFORM_PLUGIN_PATH -u QML2_IMPORT_PATH -u QML_IMPORT_PATH \
    QT_QPA_PLATFORM=cocoa "$destination/MacOS/Aurora" --check-native \
    "$destination/Resources/ui/desktop/app/qml/Main.qml"
fi

mkdir -p "$destination/Resources"
cp "$desktop/Assets/Aurora.png" "$destination/Resources/AuroraStreamBrand.png"
