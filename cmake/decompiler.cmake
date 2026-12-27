# Cargo owns the upstream workspace and its incremental build. The client
# has no link dependency on it; the distribution includes the executable.
find_program(CARGO cargo REQUIRED)
set(decompiler_source "${PROJECT_SOURCE_DIR}/tools/wf-luau-decompiler")
set(decompiler_build "${PROJECT_SOURCE_DIR}/_build/tools/decompiler")
set(decompiler "${PROJECT_BINARY_DIR}/bin/wf-luau-decompiler")
set(tool "${decompiler_build}/release/wf-luau-decompiler")
file(GLOB manifests CONFIGURE_DEPENDS "${decompiler_source}/*/Cargo.toml")
add_custom_command(OUTPUT "${decompiler}"
  COMMAND "${CMAKE_COMMAND}" -E env --unset=RUSTC_WRAPPER --unset=RUSTC_WORKSPACE_WRAPPER
    RUSTC_BOOTSTRAP=1 "CARGO_TARGET_DIR=${decompiler_build}"
    "${CARGO}" build --manifest-path "${decompiler_source}/Cargo.toml"
    --release --locked --package luau-lifter --bin wf-luau-decompiler
  COMMAND "${CMAKE_COMMAND}" "-Dsource=${tool}" "-Ddestination=${decompiler}"
    -P "${CMAKE_CURRENT_LIST_DIR}/StageDecompiler.cmake"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPFILE "${decompiler}.d"
  DEPENDS "${CARGO}" "${decompiler_source}/Cargo.toml" "${decompiler_source}/Cargo.lock" ${manifests}
    "${CMAKE_CURRENT_LIST_DIR}/StageDecompiler.cmake"
  DEPENDS_EXPLICIT_ONLY VERBATIM)
add_custom_target(external-decompiler ALL DEPENDS "${decompiler}")
install(PROGRAMS "${decompiler}" DESTINATION bin COMPONENT inspect)
install(FILES "${decompiler_source}/LICENSE.txt" DESTINATION share/licenses/wf-luau-decompiler COMPONENT inspect)
