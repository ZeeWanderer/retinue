set(schemas common.proto service.proto poe2/session.proto poe2/trade.proto warframe/account.proto
  warframe/builds.proto warframe/inventory.proto warframe/knowledge.proto warframe/stats.proto warframe/trading.proto warframe/world.proto)
set(generated)
foreach(schema IN LISTS schemas)
  string(REPLACE ".proto" ".pb" stem "${schema}")
  add_custom_command(OUTPUT "${stem}.h" "${stem}.cc"
    COMMAND protobuf::protoc "-I${CMAKE_CURRENT_SOURCE_DIR}" "--cpp_out=${CMAKE_CURRENT_BINARY_DIR}"
      "--dependency_out=${CMAKE_CURRENT_BINARY_DIR}/${stem}.d" "${schema}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${schema}" protobuf::protoc
    DEPFILE "${CMAKE_CURRENT_BINARY_DIR}/${stem}.d"
    DEPENDS_EXPLICIT_ONLY VERBATIM)
  list(APPEND generated "${stem}.h" "${stem}.cc")
endforeach()
