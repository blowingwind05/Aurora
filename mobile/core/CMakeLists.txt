cmake_minimum_required(VERSION 3.22)
project(aurora_core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(MOONLIGHT_COMMON_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../../desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c"
)

# 1. Build upstream ENet static library (used by moonlight-common-c control/input stream)
set(ENET_DIR "${MOONLIGHT_COMMON_DIR}/enet")
add_library(aurora_enet STATIC
    "${ENET_DIR}/callbacks.c"
    "${ENET_DIR}/compress.c"
    "${ENET_DIR}/host.c"
    "${ENET_DIR}/list.c"
    "${ENET_DIR}/packet.c"
    "${ENET_DIR}/peer.c"
    "${ENET_DIR}/protocol.c"
    "${ENET_DIR}/unix.c"
    "${ENET_DIR}/win32.c"
)
target_include_directories(aurora_enet PUBLIC "${ENET_DIR}/include")
if(WIN32)
    # ENet supplies fallback typedefs only for SDKs whose qos2.h omits them.
    include(CheckTypeSize)
    set(CMAKE_EXTRA_INCLUDE_FILES winsock2.h qos2.h)
    foreach(type QOS_FLOWID PQOS_FLOWID)
        check_type_size(${type} HAS_${type} BUILTIN_TYPES_ONLY LANGUAGE C)
        if(HAS_${type})
            target_compile_definitions(aurora_enet PRIVATE HAS_${type}=1)
        endif()
    endforeach()
    unset(CMAKE_EXTRA_INCLUDE_FILES)
    target_link_libraries(aurora_enet PUBLIC ws2_32 winmm)
else()
    target_compile_definitions(aurora_enet PRIVATE
        HAS_FCNTL=1
        HAS_IOCTL=1
        HAS_POLL=1
        HAS_GETADDRINFO=1
        HAS_GETNAMEINFO=1
        HAS_INET_PTON=1
        HAS_INET_NTOP=1
        HAS_MSGHDR_FLAGS=1
        HAS_SOCKLEN_T=1
    )
endif()

# 2. Build upstream moonlight-common-c-aurora + Aurora self-contained PlatformCrypto
set(ML_SOURCES
    "${MOONLIGHT_COMMON_DIR}/src/AudioStream.c"
    "${MOONLIGHT_COMMON_DIR}/src/ByteBuffer.c"
    "${MOONLIGHT_COMMON_DIR}/src/Connection.c"
    "${MOONLIGHT_COMMON_DIR}/src/ConnectionTester.c"
    "${MOONLIGHT_COMMON_DIR}/src/ControlStream.c"
    "${MOONLIGHT_COMMON_DIR}/src/FakeCallbacks.c"
    "${MOONLIGHT_COMMON_DIR}/src/InputStream.c"
    "${MOONLIGHT_COMMON_DIR}/src/LinkedBlockingQueue.c"
    "${MOONLIGHT_COMMON_DIR}/src/Misc.c"
    "${MOONLIGHT_COMMON_DIR}/src/Platform.c"
    "${MOONLIGHT_COMMON_DIR}/src/PlatformSockets.c"
    "${MOONLIGHT_COMMON_DIR}/src/RecorderCallbacks.c"
    "${MOONLIGHT_COMMON_DIR}/src/RtpAudioQueue.c"
    "${MOONLIGHT_COMMON_DIR}/src/RtpVideoQueue.c"
    "${MOONLIGHT_COMMON_DIR}/src/RtspConnection.c"
    "${MOONLIGHT_COMMON_DIR}/src/RtspParser.c"
    "${MOONLIGHT_COMMON_DIR}/src/SdpGenerator.c"
    "${MOONLIGHT_COMMON_DIR}/src/SimpleStun.c"
    "${MOONLIGHT_COMMON_DIR}/src/VideoDepacketizer.c"
    "${MOONLIGHT_COMMON_DIR}/src/VideoStream.c"
    "${MOONLIGHT_COMMON_DIR}/reedsolomon/rs.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/aurora_platform_crypto.c"
)

add_library(aurora_moonlight_common STATIC ${ML_SOURCES})
target_include_directories(aurora_moonlight_common
    PUBLIC  "${MOONLIGHT_COMMON_DIR}/src"
    PRIVATE "${MOONLIGHT_COMMON_DIR}/reedsolomon"
)
target_compile_definitions(aurora_moonlight_common PRIVATE HAS_SOCKLEN_T NDEBUG)
target_link_libraries(aurora_moonlight_common PUBLIC aurora_enet)
if(WIN32)
    target_link_libraries(aurora_moonlight_common PUBLIC ws2_32 winmm bcrypt)
elseif(ANDROID)
    target_link_libraries(aurora_moonlight_common PUBLIC log)
endif()

# 3. Build unified Aurora Core library (Presence, Pairing, Bitrate v2, Touchpad, Route, Moonlight Bridge)
add_library(auroracore STATIC
    src/aurora_core.c
    src/aurora_moonlight_bridge.c
)
set_target_properties(auroracore PROPERTIES OUTPUT_NAME AuroraMobileBridge)
target_include_directories(auroracore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/AuroraShared.cmake")
target_link_libraries(auroracore PUBLIC Aurora::Shared aurora_moonlight_common)
if(UNIX AND NOT APPLE)
    target_link_libraries(auroracore PUBLIC m)
endif()

option(AURORA_CORE_BUILD_TESTS "Build aurora_core unit tests" ON)
if(AURORA_CORE_BUILD_TESTS AND NOT ANDROID AND NOT IOS)
    enable_testing()
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/session/tests"
                     "${CMAKE_CURRENT_BINARY_DIR}/shared-tests")
    add_executable(aurora_core_test tests/aurora_core_test.c)
    target_link_libraries(aurora_core_test PRIVATE auroracore)
    add_test(NAME aurora_core_test COMMAND aurora_core_test)
    add_executable(aurora_receive_test tests/aurora_receive_test.c)
    target_link_libraries(aurora_receive_test PRIVATE auroracore)
    add_test(NAME aurora_receive_test COMMAND aurora_receive_test)
    add_executable(aurora_format_test tests/aurora_format_test.c)
    target_include_directories(aurora_format_test PRIVATE "${MOONLIGHT_COMMON_DIR}/reedsolomon")
    target_link_libraries(aurora_format_test PRIVATE auroracore)
    add_test(NAME aurora_format_test COMMAND aurora_format_test)
endif()
