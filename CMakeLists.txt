cmake_minimum_required(VERSION 3.30)

# CMAKE_LINKER alone does not select the linker used by Clang's driver.
find_program(RETINUE_LLD ld.lld REQUIRED NO_CACHE)
set(CMAKE_LINKER_TYPE LLD)

option(BUILD_TESTING "Build C++ correctness tests" ON)
if(BUILD_TESTING)
  list(APPEND VCPKG_MANIFEST_FEATURES tests)
endif()
file(GLOB_RECURSE port_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ports/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS VERSION vcpkg.json ${port_files})
file(STRINGS VERSION retinue_version LIMIT_COUNT 1)
# vcpkg runs during project(). Its binary archive must already exist then,
# including when Ninja regenerates without a preset environment.
if(NOT DEFINED ENV{VCPKG_DEFAULT_BINARY_CACHE} AND NOT DEFINED ENV{VCPKG_BINARY_SOURCES})
  set(ENV{VCPKG_DEFAULT_BINARY_CACHE} "${CMAKE_CURRENT_SOURCE_DIR}/.cache/vcpkg/archives")
  file(MAKE_DIRECTORY "$ENV{VCPKG_DEFAULT_BINARY_CACHE}")
endif()
project(Retinue VERSION ${retinue_version} LANGUAGES C CXX)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Retinue clients target Clang on Linux.")
endif()

find_package(WebP CONFIG REQUIRED)
find_package(yyjson CONFIG REQUIRED)
find_package(Threads REQUIRED)
include(CTest)
if(BUILD_TESTING)
  find_package(doctest CONFIG REQUIRED)
endif()

# Only the unmodularized dependencies go through ccache. A cached object
# without the matching BMI is not a valid module build.
function(retinue_raster_dependencies)
  find_program(CCACHE ccache)
  if(CCACHE)
    set(launcher "${CCACHE}" "cache_dir=${CMAKE_CURRENT_SOURCE_DIR}/.cache/ccache")
    set(CMAKE_C_COMPILER_LAUNCHER "${launcher}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${launcher}")
  endif()
  set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
  set(ASMJIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/asmjit")
  set(BLEND2D_STATIC ON)
  set(BLEND2D_NO_INSTALL ON)
  set(BLEND2D_TEST OFF)
  set(BLEND2D_RETINUE_TEST ${BUILD_TESTING})
  set(BLEND2D_DEMOS OFF)
  add_subdirectory(vendor/blend2d blend2d EXCLUDE_FROM_ALL SYSTEM)
endfunction()
retinue_raster_dependencies()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
# Clang checks thread mode when importing BMIs, including in test consumers.
add_compile_options(-pthread -fno-exceptions)
add_link_options("LINKER:--build-id")

if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT CMAKE_JOB_POOL_LINK)
  # Linking many full DWARF images at once evicts their shared inputs.
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS debug_links=2)
  set(CMAKE_JOB_POOL_LINK debug_links)
endif()

# Declspec property access is a module compatibility option. All first-party
# C++ importers and exporters must agree, including ordinary non-view sources.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fdeclspec>")
add_library(retinue_ui_dialect STATIC)
set_target_properties(retinue_ui_dialect PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_sources(retinue_ui_dialect PUBLIC FILE_SET CXX_MODULES FILES src/ui/dialect.cppm)
add_subdirectory(tools/viewc)
include(cmake/Views.cmake)
# Keep viewc, the compiler plugin and their common dialect BMI uninstrumented.
include(cmake/ReleaseProfiles.cmake)
add_subdirectory(src)
retinue_render_profile()
if(BUILD_TESTING)
  add_subdirectory(test)
endif()
