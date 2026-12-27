# The Win32 helper runs under Proton. Clang and LLD compile and link it;
# MinGW supplies the Windows SDK, startup objects and import libraries.
find_program(MINGW_DRIVER x86_64-w64-mingw32-gcc REQUIRED)
find_program(BRIDGE_LINKER ld.lld REQUIRED)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MINGW_DRIVER}")
execute_process(COMMAND "${MINGW_DRIVER}" -print-sysroot OUTPUT_VARIABLE winroot
  OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${MINGW_DRIVER}" -print-libgcc-file-name OUTPUT_VARIABLE winruntime
  OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
get_filename_component(winlibs "${winruntime}" DIRECTORY)
set(bridge_source "${CMAKE_CURRENT_SOURCE_DIR}/debug_output.c")
set(bridge_target "${PROJECT_BINARY_DIR}/libexec/wfcompanion-debug-output.exe")
# The standalone checker must not parse this unit against Linux headers.
set(bridge_flags "${CMAKE_CURRENT_BINARY_DIR}/debug-bridge.rsp")
file(GENERATE OUTPUT "${bridge_flags}" CONTENT
  "--target=x86_64-w64-mingw32 \"--sysroot=${winroot}\" -std=c11 -Os -Wall -Wextra -Werror\n")
# Clang's depfile covers the Windows headers, but not MinGW startup objects
# or import libraries. Resolve those from the same SDK, not the host linker.
set(bridge_inputs)
foreach(name IN ITEMS crt2.o crtbegin.o crtend.o libmingw32.a libgcc.a libgcc_eh.a
    libmoldname.a libmingwex.a libmsvcrt.a libadvapi32.a libshell32.a libuser32.a libkernel32.a)
  execute_process(COMMAND "${MINGW_DRIVER}" "-print-file-name=${name}" OUTPUT_VARIABLE lib
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  if(NOT EXISTS "${lib}")
    message(FATAL_ERROR "MinGW SDK missing ${name}")
  endif()
  file(REAL_PATH "${lib}" lib)
  list(APPEND bridge_inputs "${lib}")
endforeach()
add_custom_command(OUTPUT "${bridge_target}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROJECT_BINARY_DIR}/libexec"
  COMMAND "${CMAKE_C_COMPILER}" "@${bridge_flags}" "-L${winlibs}" "--ld-path=${BRIDGE_LINKER}" -s
    -MD -MF "${bridge_target}.d" -MT "${bridge_target}" "${bridge_source}" -o "${bridge_target}"
  DEPENDS "${bridge_source}" "${bridge_flags}" "${CMAKE_C_COMPILER}" "${BRIDGE_LINKER}" "${MINGW_DRIVER}" ${bridge_inputs}
  DEPFILE "${bridge_target}.d" DEPENDS_EXPLICIT_ONLY VERBATIM)
add_custom_target(warframe-debug-bridge ALL DEPENDS "${bridge_target}")
install(PROGRAMS "${bridge_target}" DESTINATION libexec COMPONENT wfcompanion)
install(PROGRAMS "${bridge_target}" DESTINATION libexec COMPONENT inspect EXCLUDE_FROM_ALL)
