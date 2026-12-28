find_package(unofficial-liblzf CONFIG REQUIRED)
set(script_data "${PROJECT_SOURCE_DIR}/assets/warframe/luau")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${script_data}/profiles/d01b5cb5cff5.json" "${script_data}/profiles/45fa6ad0769c.json"
  "${script_data}/features.json")
file(READ "${script_data}/profiles/d01b5cb5cff5.json" profile_d01b)
file(READ "${script_data}/profiles/45fa6ad0769c.json" profile_45fa)
file(READ "${script_data}/features.json" feature_list)
configure_file(data.inc.in warframe_data.inc @ONLY)
add_library(retinue_warframe STATIC)
target_sources(retinue_warframe PUBLIC FILE_SET CXX_MODULES FILES
  builds.cppm process.cppm resources.cppm decoder.cppm scripts.cppm
  events.cppm layout.cppm controls_p.cppm serializer_p.cppm ui/state.cppm ui/recording.cppm
  player/state.cppm player/reports.cppm combat/state.cppm responses/state.cppm
  PRIVATE player/account.cpp responses/reader.cpp responses/sampler.cpp responses/layout.cpp
  PRIVATE damage.cpp combat/pool.cpp combat/tracker.cpp
  PRIVATE player/records.cpp player/stacks.cpp player/pools.cpp player/weapon.cpp
  PRIVATE ui/registry.cpp ui/objects.cpp ui/relics.cpp
    ui/geometry.cpp ui/kiosk.cpp
  PRIVATE layout.cpp equipment.cpp attachments.cpp inventory.cpp display.cpp movies.cpp
  PRIVATE bytecode.cpp dialect.cpp events.cpp bridge.cpp)
target_include_directories(retinue_warframe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(retinue_warframe SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_link_libraries(retinue_warframe PUBLIC retinue_game retinue_image retinue_document
  PRIVATE unofficial::liblzf::liblzf utf8_range::utf8_range yyjson::yyjson Threads::Threads ${CMAKE_DL_LIBS})

include("${PROJECT_SOURCE_DIR}/cmake/debug-bridge.cmake")
