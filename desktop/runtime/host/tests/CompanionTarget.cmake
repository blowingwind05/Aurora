# Standalone MSVC fixtures use the same sources and JSON dependency as AuroraHost.
find_package(OpenSSL REQUIRED COMPONENTS SSL Crypto)
find_path(AURORA_JSON_INCLUDE_DIR nlohmann/json.hpp)
if(NOT AURORA_JSON_INCLUDE_DIR)
    include("${CMAKE_CURRENT_LIST_DIR}/../../../../engine/sunshine-aurora/cmake/dependencies/nlohmann_json.cmake")
endif()

set(companion_dir "${CMAKE_CURRENT_LIST_DIR}/..")
function(target_host_companion target)
    target_sources(${target} PRIVATE
        "${companion_dir}/AuroraHostCompanion.cpp"
        "${companion_dir}/AuroraHostCompanionClipboard.cpp"
        "${companion_dir}/AuroraHostCompanionFiles.cpp")
    target_include_directories(${target} PRIVATE "${companion_dir}")
    if(AURORA_JSON_INCLUDE_DIR)
        target_include_directories(${target} PRIVATE "${AURORA_JSON_INCLUDE_DIR}")
    else()
        target_link_libraries(${target} PRIVATE nlohmann_json::nlohmann_json)
    endif()
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    target_link_libraries(${target} PRIVATE OpenSSL::SSL OpenSSL::Crypto ws2_32 wtsapi32 shell32
        user32 advapi32 ole32 oleaut32 uuid ntdll powrprof)
endfunction()
