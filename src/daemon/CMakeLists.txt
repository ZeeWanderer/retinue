find_package(libuv CONFIG REQUIRED)
find_package(libwebsockets CONFIG REQUIRED)
find_package(CURL CONFIG REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(ZLIB REQUIRED)
find_package(LibLZMA REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
add_library(retinue_history STATIC)
target_sources(retinue_history PUBLIC FILE_SET CXX_MODULES FILES storage/history.cppm storage/logs.cppm)
target_link_libraries(retinue_history PUBLIC retinue_protocol retinue_document PRIVATE unofficial::sqlite3::sqlite3)
add_executable(retinue-daemon
  assets.cpp generation.cpp http.cpp query.cpp runtime.cpp server.cpp
  poe2/history.cpp poe2/live.cpp poe2/player.cpp poe2/progress.cpp
  poe2/trade/catalog.cpp poe2/trade/inspect.cpp poe2/trade/links.cpp poe2/trade/listings.cpp poe2/trade/sharing.cpp
  poe2/trade/enrichment.cpp poe2/trade/derived.cpp poe2/trade/match.cpp poe2/trade/prices.cpp poe2/trade/profiles.cpp
  poe2/trade/properties.cpp poe2/trade/query.cpp poe2/trade/service.cpp
  storage/builds.cpp storage/effects.cpp storage/migration.cpp storage/records.cpp storage/resolution.cpp storage/store.cpp
  warframe/account/orders.cpp warframe/account/presence.cpp warframe/account/provider.cpp warframe/account/service.cpp
  warframe/catalog.cpp warframe/collection.cpp warframe/datasets.cpp warframe/exports.cpp warframe/fissures.cpp warframe/foundry.cpp
  warframe/appraisals.cpp warframe/gear.cpp warframe/kiosk.cpp warframe/listings.cpp warframe/market.cpp warframe/market_archive.cpp warframe/projections.cpp
  warframe/player.cpp warframe/records.cpp warframe/logs.cpp warframe/archimedea.cpp warframe/builds.cpp
  warframe/overframe/catalog.cpp warframe/overframe/service.cpp warframe/overframe/snapshot.cpp warframe/overframe/browser.cpp
  warframe/planner/service.cpp warframe/planner/results.cpp warframe/planner/snapshot.cpp warframe/planner/solver.cpp
  warframe/stats/catalog.cpp warframe/stats/effects.cpp warframe/stats/estimate.cpp
  warframe/stats/selection.cpp warframe/stats/service.cpp
  warframe/reference/service.cpp warframe/reference/codex.cpp warframe/reference/enemies.cpp warframe/reference/local.cpp
  warframe/recipes.cpp warframe/recommendations.cpp warframe/feed.cpp warframe/world.cpp
  warframe/labels.cpp warframe/activities.cpp)
target_sources(retinue-daemon PRIVATE FILE_SET CXX_MODULES FILES
  activation.cppm admission.cppm assets.cppm files.cppm generation.cppm http.cppm jobs.cppm products.cppm
  query.cppm documents_p.cppm reads.cppm runtime.cppm sessions.cppm collectors_p.cppm
  poe2/service.cppm poe2/trade/service.cppm poe2/trade/admission_p.cppm poe2/trade/json_p.cppm
  storage/credential.cppm storage/store.cppm storage/writes.cppm
  warframe/account/service.cppm
  warframe/alerts.cppm warframe/catalog.cppm warframe/collection.cppm warframe/exports.cppm warframe/gear.cppm warframe/market.cppm warframe/projections.cppm
  warframe/reference/service.cppm warframe/reference/rows_p.cppm warframe/mastery_p.cppm
  warframe/overframe/service.cppm warframe/overframe/browser_p.cppm warframe/planner/service.cppm warframe/service.cppm
  warframe/stats/service.cppm warframe/world.cppm warframe/world_data_p.cppm)
set_source_files_properties(warframe/stats/effects.cpp warframe/stats/estimate.cpp
  PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
target_include_directories(retinue-daemon SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_compile_definitions(retinue-daemon PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(retinue-daemon PRIVATE retinue_executable retinue_arguments retinue_history retinue_protocol retinue_compute retinue_document BLAKE3::blake3 CURL::libcurl OpenSSL::Crypto ZLIB::ZLIB WebP::webpdecoder LibLZMA::LibLZMA yyjson::yyjson unofficial::sqlite3::sqlite3 ${CMAKE_DL_LIBS}
  websockets $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>)
install(TARGETS retinue-daemon RUNTIME DESTINATION bin COMPONENT service)
set(overframe_adapter share/retinue/games/warframe/overframe)
configure_file(warframe/overframe/window.py "${PROJECT_BINARY_DIR}/${overframe_adapter}/window.py" COPYONLY)
install(FILES warframe/overframe/window.py DESTINATION "${overframe_adapter}" COMPONENT service)
