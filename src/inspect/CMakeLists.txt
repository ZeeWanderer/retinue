add_library(retinue_compatibility STATIC)
target_sources(retinue_compatibility PUBLIC FILE_SET CXX_MODULES FILES
  compatibility.cppm files.cppm output.cppm
  poe2/output.cppm warframe/output.cppm)
target_include_directories(retinue_compatibility SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_link_libraries(retinue_compatibility PUBLIC retinue_warframe retinue_poe2 retinue_document PRIVATE ${CMAKE_DL_LIBS})

add_executable(retinue-inspect main.cpp)
target_include_directories(retinue-inspect SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_sources(retinue-inspect PRIVATE FILE_SET CXX_MODULES FILES
  archive.cppm arguments.cppm commands.cppm daemon.cppm process.cppm
  cache/commands.cppm cache/reader.cppm
  combat/commands.cppm combat/data.cppm
  memory/capture.cppm memory/commands.cppm memory/journal.cppm
  memory/query.cppm memory/ranges.cppm memory/watch.cppm
  poe2/manifest.cppm poe2/snapshot.cppm
  scripts/changes.cppm scripts/commands.cppm scripts/coverage.cppm
  scripts/decompiler.cppm scripts/evidence.cppm scripts/inference.cppm
  scripts/json.cppm scripts/output.cppm scripts/review.cppm scripts/snapshots.cppm
  ui/capture.cppm ui/commands.cppm ui/discovery.cppm
  ui/geometry.cppm ui/output.cppm ui/text.cppm
  warframe/events.cppm warframe/gep.cppm
  warframe/player.cppm warframe/weapon.cppm)
target_compile_definitions(retinue-inspect PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(retinue-inspect PRIVATE retinue_tools retinue_compatibility retinue_arguments retinue_completion utf8_range::utf8_range)

# Keep the same bin/../libexec lookup in the build tree and installation.
set(decoder_port "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
configure_file("${decoder_port}/tools/unoodle/unoodle" "${PROJECT_BINARY_DIR}/libexec/unoodle" COPYONLY)
install(TARGETS retinue-inspect RUNTIME DESTINATION bin COMPONENT inspect)
install(CODE [[
  file(CREATE_LINK retinue-inspect "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/wfinspect" SYMBOLIC)
]] COMPONENT inspect)
install_bash_completions(inspect retinue-inspect wfinspect)
install(PROGRAMS "${PROJECT_BINARY_DIR}/libexec/unoodle" DESTINATION libexec COMPONENT inspect)
install(DIRECTORY "${decoder_port}/share/unoodle/" DESTINATION share/licenses/unoodle
  COMPONENT inspect FILES_MATCHING PATTERN "copyright" PATTERN "*.crate")

include("${PROJECT_SOURCE_DIR}/cmake/decompiler.cmake")
add_dependencies(retinue-inspect warframe-debug-bridge)
add_custom_target(inspect DEPENDS retinue-inspect external-decompiler)
