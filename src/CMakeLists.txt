# Shared across source owners. Keep single-consumer packages with their target.
find_package(PkgConfig REQUIRED)
pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
find_package(blake3 CONFIG REQUIRED)
find_package(utf8_range CONFIG REQUIRED)
find_path(PICOSHA2_INCLUDE_DIR picosha2.h REQUIRED)

# Preserve the installed bin/../{libexec,share} layout for uninstalled apps.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
add_compile_options(-Wall -Wextra -Wpedantic)

add_library(retinue_result STATIC)
target_sources(retinue_result PUBLIC FILE_SET CXX_MODULES FILES result.cppm)

add_library(retinue_document STATIC)
target_sources(retinue_document PUBLIC FILE_SET CXX_MODULES FILES document.cppm)
target_link_libraries(retinue_document PUBLIC retinue_result yyjson::yyjson)

find_package(args CONFIG REQUIRED)
add_library(retinue_arguments STATIC)
target_sources(retinue_arguments PUBLIC FILE_SET CXX_MODULES FILES arguments.cppm)
target_link_libraries(retinue_arguments PUBLIC taywee::args)
target_compile_definitions(retinue_arguments PUBLIC ARGS_NOEXCEPT PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")

add_library(retinue_completion STATIC)
target_sources(retinue_completion PUBLIC FILE_SET CXX_MODULES FILES completion.cppm)

function(install_bash_completions component)
  install(CODE "set(commands \"${ARGN}\")" COMPONENT "${component}")
  install(SCRIPT "${PROJECT_SOURCE_DIR}/cmake/completions.cmake" COMPONENT "${component}")
endfunction()

add_subdirectory(compute)
add_subdirectory(paint)
add_subdirectory(ui)
add_subdirectory(session)
add_subdirectory(wayland)
add_subdirectory(image)
add_subdirectory(poe2)
add_subdirectory(warframe)
add_subdirectory(protocol)
add_subdirectory(tools)

add_subdirectory(daemon)
add_subdirectory(arc)
add_subdirectory(cli)
add_subdirectory(inspect)
include("${PROJECT_SOURCE_DIR}/cmake/Artwork.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/warframe-art.cmake")
add_subdirectory(wfcompanion apps/wfcompanion)
add_subdirectory(wfgui apps/wfgui)
add_subdirectory(poe2companion apps/poe2companion)

add_custom_target(service DEPENDS retinue retinue-daemon)
add_custom_target(clients DEPENDS poe2companion wfcompanion wfgui arccompanion inspect)
