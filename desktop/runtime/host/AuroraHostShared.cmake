# SPDX-License-Identifier: GPL-3.0-only
# Loaded by CMAKE_PROJECT_Sunshine_INCLUDE before the fork declares its targets.
# Only the wire codecs used by the host are linked here.
if(AURORA_SUNSHINE_HOST)
    if(MINGW AND (CMAKE_SOURCE_DIR MATCHES " " OR CMAKE_BINARY_DIR MATCHES " "))
        set(CMAKE_RC_COMPILE_OBJECT
            "python \"${CMAKE_CURRENT_LIST_DIR}/AuroraHostWindres.py\" -O coff <DEFINES> <INCLUDES> <FLAGS> <SOURCE> <OBJECT>")
    endif()
    cmake_language(DEFER CALL target_sources aurora_sunshine_engine PRIVATE
        src/aurora_identity.c src/aurora_bitrate.c src/aurora_session_wire.c src/aurora_display_wire.c)
endif()
