option(RETINUE_FULL_LTO "Enable Clang full LTO for release builds" OFF)
set(RETINUE_PGO OFF CACHE STRING "Clang IR profiling mode")
set_property(CACHE RETINUE_PGO PROPERTY STRINGS OFF GENERATE USE)
set(RETINUE_PROFILE "" CACHE FILEPATH "Client or shared .profdata for RETINUE_PGO=USE")

if(NOT RETINUE_PGO MATCHES "^(OFF|GENERATE|USE)$")
  message(FATAL_ERROR "RETINUE_PGO must be OFF, GENERATE or USE")
endif()
if(NOT RETINUE_FULL_LTO AND RETINUE_PGO STREQUAL "OFF")
  return()
endif()
if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "Use a separate Release build directory for LTO and PGO")
endif()

set(profile_options)
if(RETINUE_FULL_LTO)
  list(APPEND profile_options -flto=full)
endif()

if(NOT RETINUE_PGO STREQUAL "OFF")
  # A commit ID misses local edits and untracked module sources.
  file(REAL_PATH "${CMAKE_CXX_COMPILER}" compiler)
  file(GLOB_RECURSE inputs CONFIGURE_DEPENDS
    src/* test/*.cpp test/*.cppm tools/viewc/* tools/artwork/* cmake/* assets/warframe/luau/*.json
    assets/*.svg assets/*.png test/wfcompanion/fixtures/relic-parts/*.png
    vendor/asmjit/asmjit/* vendor/blend2d/blend2d/*)
  set(metadata CMakeLists.txt VERSION vcpkg.json test/CMakeLists.txt
    vendor/asmjit/CMakeLists.txt vendor/blend2d/CMakeLists.txt
    assets/poe2/experience.json)
  list(TRANSFORM metadata PREPEND "${PROJECT_SOURCE_DIR}/")
  list(APPEND inputs ${metadata} "${compiler}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs})
  set(identity "${CMAKE_CXX_COMPILER_VERSION}:${CMAKE_CXX_FLAGS}:${CMAKE_CXX_FLAGS_RELEASE}")
  foreach(input IN LISTS inputs)
    file(SHA256 "${input}" digest)
    string(APPEND identity "\n${input}:${digest}")
  endforeach()
  string(SHA256 fingerprint "${identity}")
  set(identity "${compiler}\n${fingerprint}\n")

  if(RETINUE_PGO STREQUAL "GENERATE")
    file(CONFIGURE OUTPUT pgo-training.txt CONTENT "${identity}")
    # Raster workers can increment the same counter concurrently.
    set(counter_updates -fprofile-update=atomic)
    list(APPEND profile_options -fprofile-generate)
  else()
    if(NOT RETINUE_PROFILE MATCHES "\\.profdata$" OR NOT EXISTS "${RETINUE_PROFILE}"
        OR NOT EXISTS "${RETINUE_PROFILE}.identity")
      message(FATAL_ERROR "Set RETINUE_PROFILE to a .profdata produced by scripts/train-pgo.py")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RETINUE_PROFILE}.identity")
    file(READ "${RETINUE_PROFILE}.identity" trained)
    if(NOT trained STREQUAL identity)
      message(FATAL_ERROR "PGO source or compiler mismatch; rebuild GENERATE and retrain")
    endif()
    # Ninja tracks flags, not the contents of a file named in a flag.
    file(SHA256 "${RETINUE_PROFILE}" digest)
    set(profile "${PROJECT_BINARY_DIR}/pgo/${digest}.profdata")
    configure_file("${RETINUE_PROFILE}" "${profile}" COPYONLY)
    list(APPEND profile_options "-fprofile-use=${profile}")
  endif()
endif()

# Blend2D (including embedded AsmJit) was defined before the first-party flags.
target_compile_options(blend2d PRIVATE ${profile_options} ${counter_updates})
add_compile_options(${profile_options} ${counter_updates})
add_link_options(${profile_options})
