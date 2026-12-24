# SPDX-License-Identifier: GPL-3.0-only
# Run at configure time so Gradle, Android Studio and direct CMake builds use
# the same verified inputs. No host/JVM build needs an Android codec library.
include_guard(GLOBAL)
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../../../../.." ABSOLUTE)
set(_cache "${_root}/.local/cache/android-ffmpeg")
set(_version 8.1.4)
set(_archive "ffmpeg-${_version}.tar.xz")
set(_sha 8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac)

function(aurora_fetch_verified name url hash)
    set(path "${_cache}/${name}")
    if(EXISTS "${path}")
        file(SHA256 "${path}" actual)
        if(NOT actual STREQUAL hash)
            message(FATAL_ERROR "Invalid SHA256 for ${path}. Remove the damaged cache entry and retry.")
        endif()
    else()
        file(DOWNLOAD "${url}" "${path}.part" EXPECTED_HASH "SHA256=${hash}"
             TLS_VERIFY ON TIMEOUT 300 INACTIVITY_TIMEOUT 60)
        file(RENAME "${path}.part" "${path}")
    endif()
endfunction()

function(aurora_prepare_ffmpeg)
    file(MAKE_DIRECTORY "${_cache}")
    file(LOCK "${_cache}/download.lock" GUARD FUNCTION TIMEOUT 600)
    aurora_fetch_verified("${_archive}" "https://ffmpeg.org/releases/${_archive}" "${_sha}")
    if(CMAKE_HOST_WIN32)
        # The repo MSYS2 bootstrap includes bash and tar but may lack make.
        set(pkg make-4.4.1-3-x86_64.pkg.tar.zst)
        aurora_fetch_verified("${pkg}" "https://repo.msys2.org/msys/x86_64/${pkg}"
            af0bdba17f06fe037f0194069adaa31a8fe45f1a11381501896aea1fae37bd5d)
        if(NOT EXISTS "${_cache}/tools/usr/bin/make.exe")
            file(ARCHIVE_EXTRACT INPUT "${_cache}/${pkg}" DESTINATION "${_cache}/tools"
                 PATTERNS usr/bin/make.exe)
        endif()
        file(SHA256 "${_cache}/tools/usr/bin/make.exe" actual)
        if(NOT actual STREQUAL "91b7e155590d59db22e5eb0a3ffeec6350149f70f9ed2c242d133e584eb72fee")
            message(FATAL_ERROR "Unexpected MSYS2 make binary in ${_cache}/tools")
        endif()
    endif()
endfunction()

function(aurora_build_ffmpeg dir)
    file(MAKE_DIRECTORY "${dir}")
    file(LOCK "${dir}/build.lock" GUARD FUNCTION TIMEOUT 1200)
    if(EXISTS "${dir}/complete" AND EXISTS "${dir}/libavcodec/libavcodec.a"
       AND EXISTS "${dir}/libavutil/libavutil.a" AND EXISTS "${dir}/public/libavcodec/avcodec.h"
       AND EXISTS "${dir}/public/libavutil/avconfig.h")
        return()
    endif()
    aurora_prepare_ffmpeg()
    if(CMAKE_HOST_WIN32)
        find_program(bash NAMES bash.exe PATHS "${_root}/.local/toolchains/msys64/usr/bin"
                     "C:/msys64/usr/bin" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    else()
        find_program(bash bash NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    endif()
    include(ProcessorCount)
    ProcessorCount(jobs)
    if(jobs LESS 1 OR jobs GREATER 10)
        set(jobs 10)
    endif()
    get_filename_component(bin "${CMAKE_C_COMPILER}" DIRECTORY)
    configure_file("${_script}" "${dir}/prepare.sh" @ONLY NEWLINE_STYLE UNIX)
    message(STATUS "Building FFmpeg ${_version} HEVC for ${ANDROID_ABI} (see ${dir}/build.log)")
    execute_process(COMMAND "${bash}" ./prepare.sh "${bin}" "${ANDROID_ABI}" "${_version}" "${jobs}"
        WORKING_DIRECTORY "${dir}" OUTPUT_FILE "${dir}/build.log" ERROR_FILE "${dir}/build.log"
        COMMAND_ERROR_IS_FATAL ANY)
    file(TOUCH "${dir}/complete")
endfunction()

set(_script "${CMAKE_CURRENT_LIST_DIR}/build-ffmpeg.sh")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_script}")
file(SHA256 "${_script}" _recipe)
string(SHA256 _key "${_sha}:${_recipe}:${CMAKE_ANDROID_NDK_VERSION}:${CMAKE_C_COMPILER_VERSION}:${CMAKE_HOST_SYSTEM_NAME}")
string(SUBSTRING "${_key}" 0 16 _key)
set(_dir "${_cache}/${_key}/${ANDROID_ABI}")
aurora_build_ffmpeg("${_dir}")
add_library(AuroraAndroidFFmpeg INTERFACE)
target_include_directories(AuroraAndroidFFmpeg SYSTEM INTERFACE "${_dir}/public")
target_link_libraries(AuroraAndroidFFmpeg INTERFACE
    "${_dir}/libavcodec/libavcodec.a" "${_dir}/libavutil/libavutil.a" android mediandk m atomic)
