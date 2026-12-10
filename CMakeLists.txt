cmake_minimum_required(VERSION 3.25)

# Single source of truth for name and version (spec 14.7).
project(OrchestraDesk
  VERSION 0.1.0
  DESCRIPTION "Orchestra Desk – native C++ AI assistant"
  LANGUAGES CXX)

set(OD_APP_NAME "Orchestra Desk" CACHE STRING "User-visible application name")
set(OD_APP_ID "orchestra-desk" CACHE STRING "Executable / package id")
set(OD_QT_MIN_VERSION "6.5" CACHE STRING "Minimum Qt 6 version (6.5 LTS per ADR-0001)")

option(OD_BUILD_TESTS "Build tests" ON)
option(OD_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(OD_ENABLE_ASAN "Build with AddressSanitizer + UBSan" OFF)
option(OD_ENABLE_TSAN "Build with ThreadSanitizer" OFF)
option(OD_BUILD_FUZZERS "Build libFuzzer targets (Clang only, implies ASan+UBSan)" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OdCompilerOptions)
include(OdBuildInfo)
include(OdEmbed)

find_package(Qt6 ${OD_QT_MIN_VERSION} REQUIRED COMPONENTS Core Gui Widgets Network LinguistTools)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(md4c CONFIG REQUIRED)
find_package(yaml-cpp CONFIG REQUIRED)
find_package(libzip CONFIG REQUIRED)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)  # Ed25519 update signatures (ADR-0016)
include(OdThirdParty)

qt_standard_project_setup()

add_subdirectory(src)

if(OD_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Repository policy check (acceptance 17.1.2): no JS/TS/QML/Python outside allowed folders.
add_test(NAME policy.no_forbidden_languages
  COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckForbiddenFiles.cmake)

include(OdInstall)
