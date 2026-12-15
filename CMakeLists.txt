cmake_minimum_required(VERSION 3.20)
project(DetroitSDK LANGUAGES C CXX)

# Detroit: Become Human — SDK / Script Hook
# Steam build only (app 1222140). x64. Single-player, offline.
#
# Toolchain: intentionally generator-agnostic. Verified to build with
# MinGW-w64 UCRT (gcc 16). The MSVC path is retained but unverified on this
# machine; note the three assembly-thunk hooks (thunks.S) are GNU-assembler only
# and are omitted from MSVC builds. See docs/history/phase0-baseline.md.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

option(DBH_BUILD_DBHOOK "Build DBHook.dll (injection + hook spine)" ON)
option(DBH_BUILD_DBHSDK "Build DBHSDK static library" ON)
option(DBH_BUILD_LAUNCHER "Build DBHLauncher.exe (injector)" ON)
option(DBH_BUILD_PROXY "Build DXGI_Helper.dll proxy" ON)
option(DBH_BUILD_SAMPLE_PLUGIN "Build the sample native plugin" ON)
option(DBH_BUILD_FAULT_TEST_PLUGIN "Build the opt-in plugin that faults for crash-guard testing" OFF)
option(DBH_BUILD_TOOLS "Build offline helper tools (verify_anchors)" ON)
option(DBH_BUILD_TESTS "Build the engine-independent unit tests" ON)

# Vendored MinHook (BSD-2-Clause) — the hook engine backing DBHook.
add_subdirectory(third_party/minhook)

if(DBH_BUILD_DBHSDK)
  add_subdirectory(src/DBHSDK)
endif()

if(DBH_BUILD_DBHOOK)
  add_subdirectory(src/DBHook)
endif()

if(DBH_BUILD_LAUNCHER)
  add_subdirectory(src/DBHLauncher)
endif()

if(DBH_BUILD_PROXY)
  add_subdirectory(src/DBHProxy)
endif()

if(DBH_BUILD_SAMPLE_PLUGIN)
  add_subdirectory(src/DBHPluginSample)
endif()

if(DBH_BUILD_FAULT_TEST_PLUGIN)
  add_subdirectory(src/DBHPluginFaultTest)
endif()

if(DBH_BUILD_TOOLS)
  add_subdirectory(tools)
endif()

if(DBH_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
