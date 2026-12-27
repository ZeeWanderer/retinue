find_package(Protobuf CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
add_library(retinue_protocol STATIC)
include(schemas.cmake)
set_source_files_properties(${generated} PROPERTIES CXX_SCAN_FOR_MODULES OFF
  COMPILE_OPTIONS "-Wno-nullability-extension")
target_sources(retinue_protocol
  PUBLIC FILE_SET CXX_MODULES FILES datasets.cppm common.cppm types.cppm operations.cppm connection.cppm warframe/account.cppm
    mutation.cppm poe2/session.cppm poe2/trade.cppm warframe/alerts.cppm warframe/archive.cppm
    warframe/builds.cppm warframe/inventory.cppm warframe/knowledge.cppm warframe/stats.cppm warframe/stats_config.cppm
    warframe/trading.cppm warframe/world.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES codec_p.cppm
  PRIVATE operations.cpp sessions.cpp schema.cpp artwork.cpp datasets.cpp warframe/account.cpp ${generated}
    poe2/session.cpp poe2/trade.cpp
    warframe/rotation.cpp warframe/inventory.cpp warframe/arsenal.cpp warframe/gear.cpp warframe/world.cpp warframe/trading.cpp
    warframe/builds.cpp warframe/documents.cpp warframe/imports.cpp warframe/forma.cpp warframe/stats.cpp)
target_include_directories(retinue_protocol PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(retinue_protocol PUBLIC retinue_system retinue_poe2_model PRIVATE protobuf::libprotobuf yyjson::yyjson ZLIB::ZLIB)
