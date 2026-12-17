cmake_minimum_required(VERSION 3.24)
project(denbar_instance LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The instance service requires Windows")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(STREAM_ROOT "../../.." ABSOLUTE)
include("${STREAM_ROOT}/cmake/dependencies/nlohmann_json.cmake")
find_package(Boost CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
if(NOT TARGET SQLite3::SQLite3)
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
endif()

# This isolated build is intentionally not installed by the media package.
add_executable(denbar-instance
    main.cpp
    gateway.cpp
    protocol.cpp
    command_journal.cpp
    lease.cpp
    recycle.cpp
    local_media_client.cpp
    windows_probe.cpp)
target_include_directories(denbar-instance SYSTEM PRIVATE "${STREAM_ROOT}/third-party")
target_compile_definitions(denbar-instance PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(denbar-instance PRIVATE -Wall -Wextra -Wa,-mbig-obj)
target_link_libraries(denbar-instance PRIVATE
    Boost::headers OpenSSL::SSL OpenSSL::Crypto SQLite3::SQLite3 nlohmann_json::nlohmann_json
    ws2_32 mswsock advapi32 userenv wtsapi32 d3d11 dxgi ole32 shell32)
option(DENBAR_TEST_PEER "Build a synthetic loopback-only WSS peer instead of the service" OFF)
if(DENBAR_TEST_PEER)
    target_compile_definitions(denbar-instance PRIVATE DENBAR_TEST_PEER)
    set_target_properties(denbar-instance PROPERTIES OUTPUT_NAME denbar-instance-test-peer)
endif()
