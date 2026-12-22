# SPDX-License-Identifier: GPL-3.0-only
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Gui)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Gui)

if(NOT TARGET Aurora::CompanionClient)
    add_subdirectory(../companion "${CMAKE_CURRENT_BINARY_DIR}/companion")
endif()
if(NOT TARGET Aurora::Security)
    add_subdirectory(../security "${CMAKE_CURRENT_BINARY_DIR}/security")
endif()
add_subdirectory(../../../runtime/stream/session-control "${CMAKE_CURRENT_BINARY_DIR}/session-control")

include(../companion/ClipboardEndpoint.cmake)
add_library(aurora_native_session STATIC
    StreamSurface.cpp StreamSurface.h
    SessionSupervisor.cpp SessionSupervisor.h SessionControl.cpp
    ClipboardSyncEngine.cpp ClipboardSyncEngine.h CompanionSession.cpp CompanionSession.h
    SessionPrivacy.cpp SessionSafety.cpp SessionDisplays.cpp SessionVideo.cpp SessionBitrate.cpp)
set_target_properties(aurora_native_session PROPERTIES AUTOMOC ON)
target_compile_features(aurora_native_session PUBLIC cxx_std_17)
target_include_directories(aurora_native_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aurora_native_session PUBLIC aurora_clipboard_endpoint Aurora::Shared Aurora::CompanionClient Aurora::Security Qt${QT_VERSION_MAJOR}::Gui aurora_native_stream
    AuroraNativeTailscale Aurora::StreamControl aurora_session_control)
if(MSVC)
    target_compile_options(aurora_native_session PRIVATE /utf-8)
endif()
if(WIN32)
    target_link_libraries(aurora_native_session PRIVATE user32)
elseif(APPLE)
    set_source_files_properties(ClipboardSyncEngine.cpp PROPERTIES COMPILE_FLAGS "-x objective-c++")
    target_link_libraries(aurora_native_session PRIVATE "-framework AppKit")
endif()
