cmake_minimum_required(VERSION 3.24)
project(denbar_instance VERSION 0.2.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The instance service requires Windows")
endif()

enable_language(RC)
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
    identity.cpp
    gateway.cpp
    protocol.cpp
    command_journal.cpp
    lease.cpp
    game_lease.cpp
    recycle.cpp
    local_media_client.cpp
    windows_probe.cpp)
target_include_directories(denbar-instance SYSTEM PRIVATE "${STREAM_ROOT}/third-party")
target_compile_definitions(denbar-instance PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN
    DENBAR_INSTANCE_VERSION="${PROJECT_VERSION}")
target_compile_options(denbar-instance PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wa,-mbig-obj>")
target_link_libraries(denbar-instance PRIVATE
    Boost::headers OpenSSL::SSL OpenSSL::Crypto SQLite3::SQLite3 nlohmann_json::nlohmann_json
    ws2_32 mswsock iphlpapi advapi32 userenv wtsapi32 d3d11 dxgi ole32 shell32)
option(DENBAR_TEST_PEER "Build a synthetic loopback-only WSS peer instead of the service" OFF)
option(DENBAR_LAB_GAME "Build the isolated LAB_GAME_01 launcher and local broker" OFF)
if(DENBAR_LAB_GAME AND DENBAR_TEST_PEER)
    message(FATAL_ERROR "The synthetic peer cannot be used with the game broker")
endif()
if(DENBAR_LAB_GAME)
    target_sources(denbar-instance PRIVATE ../launcher/broker.cpp)
    target_compile_definitions(denbar-instance PRIVATE DENBAR_LAB_GAME)
    target_link_libraries(denbar-instance PRIVATE user32)
    # The passive launcher must not place a console window over the captured game.
    add_executable(denbar-launcher WIN32 ../launcher/main.cpp)
    target_compile_definitions(denbar-launcher PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(denbar-launcher PRIVATE -Wall -Wextra)
    target_link_libraries(denbar-launcher PRIVATE shell32 advapi32 user32)
endif()
if(DENBAR_TEST_PEER)
    target_sources(denbar-instance PRIVATE simulator.cpp)
    target_compile_definitions(denbar-instance PRIVATE DENBAR_TEST_PEER)
    set_target_properties(denbar-instance PROPERTIES OUTPUT_NAME denbar-instance-test-peer)
    set(INSTANCE_DESCRIPTION "Denbar loopback test peer")
else()
    set(INSTANCE_DESCRIPTION "Denbar instance service")
    # Stage only named build outputs. Enrollment, credentials and SCM registration are host-local.
    set(_instance_programs denbar-instance)
    if(DENBAR_LAB_GAME)
        list(APPEND _instance_programs denbar-launcher)
    endif()
    install(TARGETS ${_instance_programs} RUNTIME DESTINATION . COMPONENT DenbarInstance)
    install(FILES "${STREAM_ROOT}/LICENSE" DESTINATION . COMPONENT DenbarInstance)
    install(FILES "${STREAM_ROOT}/third-party/Simple-Web-Server/LICENSE"
        DESTINATION licenses/Simple-Web-Server COMPONENT DenbarInstance)
    if(EXISTS "${json_SOURCE_DIR}/LICENSE.MIT")
        install(FILES "${json_SOURCE_DIR}/LICENSE.MIT" DESTINATION licenses/json COMPONENT DenbarInstance)
    endif()
    if(MINGW)
        get_filename_component(ucrt_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        foreach(dll IN ITEMS libcrypto-3-x64 libssl-3-x64 libsqlite3-0 libwinpthread-1 libgcc_s_seh-1 libstdc++-6)
            install(FILES "${ucrt_bin}/${dll}.dll" DESTINATION . COMPONENT DenbarInstance)
        endforeach()
        foreach(package IN ITEMS boost openssl sqlite3 libwinpthread libgcc libstdc++)
            install(DIRECTORY "${ucrt_bin}/../share/licenses/${package}" DESTINATION licenses COMPONENT DenbarInstance)
        endforeach()
    endif()
endif()
configure_file(instance.rc.in instance.rc @ONLY)
target_sources(denbar-instance PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/instance.rc")
