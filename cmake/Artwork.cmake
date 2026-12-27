# In-app symbols stay vector. Only OS icons and oversized raster sources
# require a build-time rendition, using the same reader as the application.
add_executable(retinue-art EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tools/artwork/main.cpp")
target_link_libraries(retinue-art PRIVATE retinue_paint)

function(retinue_art component source output)
  cmake_parse_arguments(ART "SHARED" "EDGE;COLOR" "" ${ARGN})
  set(input "${PROJECT_SOURCE_DIR}/${source}")
  set(file "${PROJECT_BINARY_DIR}/share/retinue/${output}")
  get_filename_component(folder "${output}" DIRECTORY)
  if(ART_EDGE)
    add_custom_command(OUTPUT "${file}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROJECT_BINARY_DIR}/share/retinue/${folder}"
      COMMAND "${CMAKE_COMMAND}" -E env LLVM_PROFILE_FILE=/dev/null
        "$<TARGET_FILE:retinue-art>" "${input}" "${ART_EDGE}" "${file}"
      DEPENDS retinue-art "${input}" VERBATIM)
    set_property(DIRECTORY APPEND PROPERTY RETINUE_RENDERED_ART "${file}")
  elseif(ART_COLOR)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" svg)
    string(REPLACE "currentColor" "${ART_COLOR}" svg "${svg}")
    string(REPLACE "fill=\"transparent\"" "fill=\"none\"" svg "${svg}")
    file(CONFIGURE OUTPUT "${file}" CONTENT "${svg}" @ONLY)
  else()
    configure_file("${input}" "${file}" COPYONLY)
  endif()
  install(FILES "${file}" DESTINATION "share/retinue/${folder}" COMPONENT "${component}")
  if(ART_SHARED)
    install(FILES "${file}" DESTINATION "share/retinue/${folder}" COMPONENT wfgui EXCLUDE_FROM_ALL)
  endif()
endfunction()

# Name lookups do not depend on the source format or adjacent installed clients.
function(retinue_catalog component owner folder)
  set(index "")
  foreach(path IN LISTS ARGN)
    string(REGEX REPLACE "^(.*)\\.(svg|png)$" "\\1" key "${path}")
    string(REGEX REPLACE "^${folder}/" "" key "${key}")
    string(APPEND index "${key}\t${path}\n")
  endforeach()
  set(file "${PROJECT_BINARY_DIR}/share/retinue/${folder}/icons.txt")
  file(CONFIGURE OUTPUT "${file}" CONTENT "${index}" @ONLY)
  install(FILES "${file}" DESTINATION "share/retinue/${folder}" COMPONENT "${component}")
  get_property(outputs DIRECTORY PROPERTY RETINUE_RENDERED_ART)
  if(outputs)
    add_custom_target(${owner}_art DEPENDS ${outputs})
    add_dependencies(${owner} ${owner}_art)
  endif()
endfunction()
