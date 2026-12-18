# SPDX-License-Identifier: GPL-3.0-only
# Desktop libraries can also be built and tested independently.
if(NOT TARGET Aurora::Shared)
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_BINARY_DIR}/aurora-shared")
endif()
