# The command parser is the single source of suggestions. Only the small
# registration script differs between the installed names and developer links.
set(root "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")
set(directory "${root}/share/bash-completion/completions")
file(MAKE_DIRECTORY "${directory}")
foreach(command IN LISTS commands)
  set(names "${command}")
  if(CMAKE_INSTALL_CONFIG_NAME STREQUAL "Debug")
    list(APPEND names "${command}d")
  endif()
  foreach(name IN LISTS names)
    execute_process(
      COMMAND bash -c [[exec -a "$0" "$1" completion bash]] "${name}" "${root}/bin/${command}"
      COMMAND_ERROR_IS_FATAL ANY OUTPUT_VARIABLE registration)
    file(CONFIGURE OUTPUT "${directory}/${name}.bash" CONTENT "${registration}" @ONLY)
  endforeach()
endforeach()
