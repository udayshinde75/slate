cmake_minimum_required(VERSION 3.24)

# The version is written once, in the header programs using Slate can see.
file(READ include/slate/config.h SLATE_CONFIG_H)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS include/slate/config.h)
foreach(part Major Minor Patch)
  if(NOT SLATE_CONFIG_H MATCHES "kVersion${part} = ([0-9]+);")
    message(FATAL_ERROR "no kVersion${part} in include/slate/config.h")
  endif()
  set(SLATE_VERSION_${part} ${CMAKE_MATCH_1})
endforeach()

project(slate VERSION ${SLATE_VERSION_Major}.${SLATE_VERSION_Minor}.${SLATE_VERSION_Patch}
        LANGUAGES CXX
        DESCRIPTION "A relational database engine built from scratch in C++20")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# Tests and tools are for working on Slate itself, not for projects that include it.
option(SLATE_BUILD_TESTS      "Build unit tests"        ${PROJECT_IS_TOP_LEVEL})
option(SLATE_BUILD_BENCHMARKS "Build benchmarks"        OFF)
option(SLATE_BUILD_TOOLS      "Build CLI and tools"     ${PROJECT_IS_TOP_LEVEL})
option(SLATE_ENABLE_ASAN      "AddressSanitizer"        OFF)
option(SLATE_ENABLE_UBSAN     "UndefinedBehaviorSan"    OFF)
option(SLATE_ENABLE_TSAN      "ThreadSanitizer"         OFF)
option(SLATE_CI               "Warnings are errors"     OFF)
option(SLATE_FAULT_INJECTION  "Enable the crash-test write seam" OFF)
option(SLATE_DEBUG_INVARIANTS "Expensive structure checks" OFF)
set(SLATE_PAGE_SIZE 8192 CACHE STRING "Page size in bytes (power of two)")

if(SLATE_FAULT_INJECTION)
  add_compile_definitions(SLATE_FAULT_INJECTION)
endif()

include(cmake/SlateWarnings.cmake)
include(cmake/SlateSanitizers.cmake)

add_subdirectory(src)

if(SLATE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
if(SLATE_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()
if(SLATE_BUILD_TOOLS)
  add_subdirectory(tools)
  add_subdirectory(examples)
endif()

message(STATUS "slate ${PROJECT_VERSION}")
message(STATUS "  build type   : ${CMAKE_BUILD_TYPE}")
message(STATUS "  page size    : ${SLATE_PAGE_SIZE}")
message(STATUS "  tests        : ${SLATE_BUILD_TESTS}")
message(STATUS "  invariants   : ${SLATE_DEBUG_INVARIANTS}")
message(STATUS "  platform     : ${CMAKE_SYSTEM_NAME}")
