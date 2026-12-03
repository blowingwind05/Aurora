# SPDX-License-Identifier: GPL-3.0-only

add_subdirectory(stream)
add_subdirectory(host)
add_subdirectory(host/admin)
add_subdirectory(host/process)
add_subdirectory(host/lifecycle)
add_subdirectory(tailscale)
add_subdirectory(stream/control)
if(WIN32)
    add_subdirectory(tailscale/system)
endif()
