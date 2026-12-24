# Android HEVC software decoder

Android CMake builds compile FFmpeg 8.1.4 from source for each requested ABI.
The app uses Android API 26 and NDK 27.3.13750724. Gradle builds both
`arm64-v8a` and `x86_64`. Host JVM tests skip this dependency.

Use the usual Android SDK setup and install Bash, GNU Make, tar and xz on
Linux. On Windows use MSYS2 at `.local/toolchains/msys64` or `C:/msys64`
with Bash, coreutils, gawk, grep, sed, tar and xz. CMake downloads a pinned
MSYS2 Make package into the project cache without changing the installation.
The arm64 build uses NEON. The x86_64 build omits external NASM assembly.

## Source and rebuild

The [official release](https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz)
was verified against its [signature](https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz.asc)
with release key `FCF986EA15E6E293A5644F10B4322F04D67658D8`.
`app/src/main/cpp/AndroidFFmpeg.cmake` pins archive hashes and checks
downloads before extraction. For offline builds prepopulate the repository
cache `.local/cache/android-ffmpeg/` with `ffmpeg-8.1.4.tar.xz` and, on
Windows, `make-4.4.1-3-x86_64.pkg.tar.zst` from the URLs in that file.

After preparing Aurora's normal Android dependencies, run
`./gradlew :app:assembleDebug` from `mobile/android` (Windows uses
`gradlew.bat`). To relink with a modified FFmpeg, apply your changes in
`app/src/main/cpp/build-ffmpeg.sh` immediately after extraction, then
run the same build. Changing the script selects a fresh cache directory.
The CMake status message gives the path to each ABI's `build.log`.
Check `config_components.h` for the HEVC decoder and parser and `config.h`
for pthreads and arm64 NEON. The packaged notices and LGPL text are in
`app/src/main/assets/licenses/`.
