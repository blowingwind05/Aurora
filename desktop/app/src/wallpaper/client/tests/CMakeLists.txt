# SPDX-License-Identifier: GPL-3.0-only
add_executable(AuroraWallpaperClientFixtures WallpaperClientFixtures.cpp)
target_link_libraries(AuroraWallpaperClientFixtures PRIVATE aurora_native_wallpaper_client Qt${QT_VERSION_MAJOR}::Gui)
foreach(fixture cache protocol storage authorization timeout refresh trust direct)
    add_test(NAME wallpaper-client-${fixture} COMMAND AuroraWallpaperClientFixtures
        ${fixture} "${CMAKE_CURRENT_SOURCE_DIR}/../../../host/tests/tls")
    set_tests_properties(wallpaper-client-${fixture} PROPERTIES TIMEOUT 20 SKIP_RETURN_CODE 77)
endforeach()
