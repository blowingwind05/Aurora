cmake_minimum_required(VERSION 3.22)
project(aurora_android_jni LANGUAGES C CXX)

set(AURORA_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core")
add_subdirectory("${AURORA_CORE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/aurora_core_build")

add_library(auroracore_jni SHARED
    aurora_jni.cpp
)

target_link_libraries(auroracore_jni PRIVATE
    auroracore
    android
    dl
    log
)

target_link_options(auroracore_jni PRIVATE "-Wl,-z,max-page-size=16384")
