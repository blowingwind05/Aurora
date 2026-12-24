# SPDX-License-Identifier: GPL-3.0-only
# Keep the same dependency versions as the bundled Sunshine sources. Fall back to
# upstream discovery on machines without the local dependency bundle.
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../.local/deps/sunshine')).Replace('\','/')
if (Test-Path -LiteralPath "$root/boost-src/CMakeLists.txt") { "-DFETCHCONTENT_SOURCE_DIR_BOOST:PATH=$root/boost-src" }
if (Test-Path -LiteralPath "$root/ffmpeg/lib") { "-DFFMPEG_PREPARED_BINARIES=$root/ffmpeg" }
foreach ($version in '11','12','13','13_1') {
    $name = "nv_codec_headers_$version"
    if (Test-Path -LiteralPath "$root/$name-src/include") { "-DCPM_${name}_SOURCE=$root/$name-src" }
}
