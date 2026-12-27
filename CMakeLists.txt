cmake_minimum_required(VERSION 3.22)
project(datacoe VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# CMake 3.24 and newer warn about URL downloads without this policy
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

include(FetchContent)
include(cmake/datacoe_config.cmake)

option(DATACOE_BUILD_TESTS "Build the datacoe test suite (testcoe)" OFF)
option(DATACOE_ENCRYPTION "Support encrypted save files using Monocypher" OFF)
option(DATACOE_LOGGING "Log through logcoe" OFF)

if(DATACOE_ENCRYPTION)
    message(STATUS "[datacoe] Encryption enabled")
    message(STATUS "[datacoe] To disable: \"set(DATACOE_ENCRYPTION OFF)\" before fetching datacoe")
    enable_language(C)
    add_subdirectory(external)
else()
    message(STATUS "[datacoe] Encryption disabled")
    message(STATUS "[datacoe] To enable: \"set(DATACOE_ENCRYPTION ON)\" before fetching datacoe")
endif()

datacoe_fetch_logcoe()
datacoe_fetch_json()
if(DATACOE_BUILD_TESTS)
    datacoe_fetch_testcoe()
endif()

find_package(Threads REQUIRED)

datacoe_generate_config_header()

add_subdirectory(include)
add_subdirectory(src)

if(DATACOE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
