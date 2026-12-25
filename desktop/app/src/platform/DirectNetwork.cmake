# SPDX-License-Identifier: GPL-3.0-only
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../../../../shared/AuroraShared.cmake")
add_library(aurora_direct_network STATIC "${CMAKE_CURRENT_LIST_DIR}/DirectNetwork.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/NetworkChange.cpp")
target_compile_features(aurora_direct_network PUBLIC cxx_std_17)
target_link_libraries(aurora_direct_network PUBLIC Aurora::Shared Qt${QT_VERSION_MAJOR}::Network)
if(WIN32)
    target_link_libraries(aurora_direct_network PRIVATE iphlpapi ws2_32)
elseif(APPLE)
    target_link_libraries(aurora_direct_network PRIVATE "-framework SystemConfiguration" "-framework CoreFoundation")
endif()
