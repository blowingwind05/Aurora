cmake_minimum_required(VERSION 3.22)
project(aurora_android_jni LANGUAGES C CXX)

set(AURORA_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core")
if(NOT ANDROID)
    # JVM unit tests load just the real portable bindings, without MediaCodec or tsnet.
    include("${AURORA_CORE_DIR}/../../shared/AuroraShared.cmake")
    find_package(JNI REQUIRED)
    add_library(aurora_shared_jni SHARED video_protocol_jni.cpp)
    target_compile_features(aurora_shared_jni PRIVATE cxx_std_17)
    target_include_directories(aurora_shared_jni PRIVATE "${AURORA_CORE_DIR}/include" ${JNI_INCLUDE_DIRS})
    target_link_libraries(aurora_shared_jni PRIVATE Aurora::Shared)
    if(WIN32)
        target_link_libraries(aurora_shared_jni PRIVATE ws2_32)
    endif()
    set_target_properties(aurora_shared_jni PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
    return()
endif()
add_subdirectory("${AURORA_CORE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/aurora_core_build")
target_compile_definitions(aurora_moonlight_common PRIVATE AURORA_ANDROID_STREAM_BIND=1)
target_compile_definitions(aurora_enet PRIVATE AURORA_ANDROID_STREAM_BIND=1)

include("${CMAKE_CURRENT_SOURCE_DIR}/AndroidFFmpeg.cmake")
add_library(auroracore_jni SHARED
    aurora_jni.cpp
    software444.cpp
    video_protocol_jni.cpp
)

target_link_libraries(auroracore_jni PRIVATE
    auroracore
    AuroraAndroidFFmpeg
    EGL
    GLESv3
    android
    dl
    log
)

target_link_options(auroracore_jni PRIVATE "-Wl,-z,max-page-size=16384")
