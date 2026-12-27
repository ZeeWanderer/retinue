# Lower to ordinary C++ before Ninja invokes clang-scan-deps, never in a
# compiler launcher (the scanner and the compiler must see identical modules).
function(retinue_views target)
  cmake_parse_arguments(PARSE_ARGV 1 view "" "" "COMPONENTS")
  get_target_property(tool_dir retinue-view-sema BINARY_DIR)
  set(plugin "${tool_dir}/${CMAKE_SHARED_MODULE_PREFIX}retinue-view-sema${CMAKE_SHARED_MODULE_SUFFIX}")
  add_dependencies(${target} retinue-view-sema)
  foreach(source IN LISTS view_UNPARSED_ARGUMENTS view_COMPONENTS)
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    file(RELATIVE_PATH relative "${PROJECT_SOURCE_DIR}" "${input}")
    set(output "${PROJECT_BINARY_DIR}/views/${relative}")
    get_filename_component(dir "${output}" DIRECTORY)
    set(outputs "${output}")
    if(source IN_LIST view_COMPONENTS)
      if(NOT source MATCHES "\\.view\\.cppm$")
        message(FATAL_ERROR "Expected a .view.cppm component partition: ${source}")
      endif()
      string(REGEX REPLACE "cppm$" "cpp" implementation "${output}")
      list(APPEND outputs "${implementation}")
      target_sources(${target} PRIVATE "${implementation}")
    endif()
    add_custom_command(OUTPUT ${outputs}
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
      COMMAND retinue-viewc "${input}" ${outputs}
      DEPENDS retinue-viewc "${input}" DEPENDS_EXPLICIT_ONLY VERBATIM)
    # A semantic plugin change affects compilation, not lexical output.
    set_source_files_properties(${outputs} PROPERTIES
      OBJECT_DEPENDS "${plugin}"
      COMPILE_OPTIONS "-fplugin=$<TARGET_FILE:retinue-view-sema>")
    if(source MATCHES "\\.cppm$")
      target_sources(${target} PRIVATE FILE_SET views TYPE CXX_MODULES
        BASE_DIRS "${PROJECT_BINARY_DIR}/views" FILES "${output}")
    else()
      target_sources(${target} PRIVATE "${output}")
    endif()
  endforeach()
endfunction()
