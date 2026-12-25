cmake_minimum_required(VERSION 3.20)
project(itch_feed_handler VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT MSVC)
  message(FATAL_ERROR "This project builds only with MSVC on Windows")
endif()

option(ITCH_ASAN "Build everything with AddressSanitizer (use a Debug build)" OFF)
option(ITCH_WERROR "Treat warnings as errors" OFF)

# Link time optimization lets the compiler inline small hot functions across
# source files even though the code lives in a static library.
include(CheckIPOSupported)
check_ipo_supported(RESULT ITCH_IPO_OK OUTPUT ITCH_IPO_MSG)
if(ITCH_IPO_OK)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
else()
  message(STATUS "LTO not available: ${ITCH_IPO_MSG}")
endif()

# One interface target carries the warning flags, so every target gets them.
add_library(itch_options INTERFACE)
target_compile_options(itch_options INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus)
if(ITCH_WERROR)
  target_compile_options(itch_options INTERFACE /WX)
endif()

if(ITCH_ASAN)
  # ASan is incompatible with the run time checks and incremental linking
  # that MSVC enables in Debug builds.
  string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
  string(REGEX REPLACE "/Zi|/ZI" "/Z7" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
  # Directory wide, so GoogleTest is built with ASan too. Mixing ASan and
  # non ASan objects fails to link because the STL annotations differ.
  add_compile_options(/fsanitize=address /Z7)
  add_link_options(/INCREMENTAL:NO)
endif()

add_library(itch_core STATIC
  src/platform.cpp
  src/parser.cpp
  src/reference_book.cpp
)
target_include_directories(itch_core PUBLIC include)
target_link_libraries(itch_core PUBLIC itch_options)

# GoogleTest is pinned to a fixed release tag so builds are reproducible.
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.14.0
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

add_executable(itch_tests
  tests/test_platform.cpp
  tests/test_parser.cpp
  tests/test_reference_book.cpp
)
target_link_libraries(itch_tests PRIVATE itch_core GTest::gtest_main)
gtest_discover_tests(itch_tests)

# Prints timer resolution, calibration and the core layout used for pinning.
add_executable(itch_sysinfo tools/sysinfo.cpp)
target_link_libraries(itch_sysinfo PRIVATE itch_core)

# Local check tool: parses a decoded ITCH file and prints counts per type.
add_executable(itch_parse_count tools/parse_count.cpp)
target_link_libraries(itch_parse_count PRIVATE itch_core)

# Local check tool: replays a decoded ITCH file through the reference book.
add_executable(itch_replay_ref tools/replay_ref.cpp)
target_link_libraries(itch_replay_ref PRIVATE itch_core)
