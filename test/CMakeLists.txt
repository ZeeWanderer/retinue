add_library(test_support STATIC support/main.cpp)
target_sources(test_support PUBLIC FILE_SET CXX_MODULES FILES support/run.cppm)
target_link_libraries(test_support PUBLIC retinue_compute doctest::doctest)
target_compile_definitions(test_support PUBLIC DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS)
add_library(test_endpoint STATIC)
target_sources(test_endpoint PUBLIC FILE_SET CXX_MODULES FILES support/endpoint.cppm)
target_link_libraries(test_endpoint PUBLIC test_support retinue_protocol)
file(SHA256 "${PROJECT_BINARY_DIR}/share/retinue/warframe/platinum.png" test_digest)

add_custom_target(retinue-tests)
add_dependencies(retinue-tests bl_retinue_worker_contract)
function(unit_suite area library)
  add_executable(unit-${area} ${ARGN})
  target_link_libraries(unit-${area} PRIVATE test_support ${library})
  target_compile_definitions(unit-${area} PRIVATE TEST_ART="${PROJECT_BINARY_DIR}/share/retinue")
  add_dependencies(retinue-tests unit-${area})
  add_test(NAME ${area} COMMAND unit-${area})
  set_tests_properties(${area} PROPERTIES TIMEOUT 30 WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    LABELS "${area}" FAIL_REGULAR_EXPRESSION "test cases: +0 ")
endfunction()

unit_suite(protocol retinue_protocol builds_protocol.cpp lifetime_protocol.cpp)
unit_suite(compute retinue_compute compute/compute.cpp)
unit_suite(image retinue_image image/evidence.cpp)
unit_suite(paint retinue_paint paint/raster.cpp paint/text.cpp)
unit_suite(ui retinue_ui ui/edit.cpp)
retinue_views(unit-ui
  ui/blocks.view.cpp ui/identity.view.cpp ui/input.view.cpp ui/motion.view.cpp
  ui/surface.view.cpp ui/views.view.cpp)
unit_suite(session retinue_artwork session/pump.cpp session/inbox.cpp session/pictures.cpp session/steam.cpp
  session/replacement.cpp)
target_link_libraries(unit-session PRIVATE WebP::webp retinue_companion retinue_launch)
target_compile_definitions(unit-session PRIVATE TEST_ICON_DIGEST="${test_digest}")
retinue_views(unit-session session/controls.view.cpp)
unit_suite(warframe retinue_warframe warframe/player.cpp warframe/serializer.cpp)
unit_suite(wfgui wfgui_presentation wfgui/navigation.cpp wfgui/preferences.cpp wfgui/session.cpp
  wfgui/catalog.cpp wfgui/workbench.cpp)
target_compile_definitions(unit-wfgui PRIVATE TEST_ICON_DIGEST="${test_digest}")
target_link_libraries(unit-wfgui PRIVATE test_endpoint)
add_library(frame_replay STATIC EXCLUDE_FROM_ALL support/frames.cpp)
target_sources(frame_replay PUBLIC FILE_SET CXX_MODULES FILES support/frames.cppm)
target_link_libraries(frame_replay PUBLIC retinue_session PRIVATE retinue_arguments yyjson::yyjson)
function(frame_benchmark area owner)
  add_executable(bench-${area} EXCLUDE_FROM_ALL ${area}/frames.cpp)
  target_link_libraries(bench-${area} PRIVATE frame_replay ${owner})
endfunction()
frame_benchmark(wfgui wfgui_examples)
frame_benchmark(wfcompanion wf_presentation)
frame_benchmark(poe2companion poe2_presentation)
find_package(benchmark CONFIG REQUIRED)
add_executable(bench-pipeline EXCLUDE_FROM_ALL support/pipeline.cpp)
target_link_libraries(bench-pipeline PRIVATE retinue_ui benchmark::benchmark_main)
unit_suite(poe2companion poe2_presentation
  poe2companion/trade.cpp poe2companion/panels.cpp poe2companion/workspace.cpp poe2companion/reload.cpp)
target_link_libraries(unit-poe2companion PRIVATE test_endpoint)
unit_suite(wfcompanion wf_presentation
  wfcompanion/inventory.cpp wfcompanion/health.cpp wfcompanion/commands.cpp
  wfcompanion/panels.cpp wfcompanion/overlays.cpp)

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_test(NAME protocol-generation COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/installation/protocol.py" "${Protobuf_PROTOC_EXECUTABLE}")
set_tests_properties(protocol-generation PROPERTIES LABELS build TIMEOUT 30)
add_test(NAME view-source COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/ui/source.py" $<TARGET_FILE:retinue-viewc>)
add_test(NAME view-semantics COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/ui/semantic.py"
  "${PROJECT_BINARY_DIR}" $<TARGET_FILE:retinue-viewc>)
set_tests_properties(view-source view-semantics PROPERTIES LABELS ui TIMEOUT 20)
add_custom_target(test-service-systemd
  COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/installation/status.py" $<TARGET_FILE:retinue>
  COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/daemon/systemd.py"
    $<TARGET_FILE:retinue-daemon> $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}"
  DEPENDS retinue-daemon retinue VERBATIM)
function(retinue_service_test scenario source)
  add_test(NAME service-${scenario} COMMAND Python3::Interpreter -B
    "${CMAKE_CURRENT_SOURCE_DIR}/daemon/${source}.py" $<TARGET_FILE:retinue-daemon>
    $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}" ${ARGN})
  set_tests_properties(service-${scenario} PROPERTIES LABELS service TIMEOUT 45
    ENVIRONMENT "RETINUE_WARFRAME_FEED=http://127.0.0.1:1")
endfunction()
foreach(scenario IN ITEMS notifications tools reference foundry replacement migration artwork player mastery sessions planner stats exile trade live)
  retinue_service_test(${scenario} ${scenario})
endforeach()
retinue_service_test(account account Accounts)
retinue_service_test(presence account Presence)
retinue_service_test(relics relics Relics)
retinue_service_test(components relics Components)
retinue_service_test(public-inventory relics PublicInventory)
retinue_service_test(market-queries relics MarketQueries)
retinue_service_test(world world World)
retinue_service_test(world-datasets world WorldDatasets)
retinue_service_test(world-snapshots world WorldSnapshots)
add_test(NAME relic-selection COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/daemon/relics.py" $<TARGET_FILE:retinue-daemon>
  $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}" --preview $<TARGET_FILE:wfcompanion>)
set_tests_properties(relic-selection PROPERTIES LABELS wfcompanion TIMEOUT 30)
add_test(NAME wfgui-service COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/wfgui/preview.py" $<TARGET_FILE:retinue-daemon>
  $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}" $<TARGET_FILE:wfgui>)
add_test(NAME wfgui-capture COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/wfgui/capture.py" $<TARGET_FILE:wfgui>)
set_tests_properties(wfgui-capture PROPERTIES LABELS wfgui TIMEOUT 30)
set_tests_properties(wfgui-service PROPERTIES LABELS wfgui TIMEOUT 30
  ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/daemon")
add_test(NAME installation COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/installation/clients.py"
  "${PROJECT_BINARY_DIR}" "${CMAKE_BUILD_TYPE}")
set_tests_properties(installation PROPERTIES TIMEOUT 60 LABELS installation)
add_test(NAME installation-gui COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/installation/gui.py"
  "${PROJECT_BINARY_DIR}")
set_tests_properties(installation-gui PROPERTIES TIMEOUT 45 LABELS installation)
add_test(NAME installation-locations COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/installation/locations.py" $<TARGET_FILE:retinue>)
set_tests_properties(installation-locations PROPERTIES TIMEOUT 30 LABELS installation)

function(client_test area binary scenario)
  add_test(NAME ${area}-${scenario} COMMAND Python3::Interpreter -B
    "${CMAKE_CURRENT_SOURCE_DIR}/${area}/${scenario}.py" $<TARGET_FILE:${binary}> ${ARGN})
  set_tests_properties(${area}-${scenario} PROPERTIES TIMEOUT 45 LABELS "${area}")
endfunction()

client_test(arc arccompanion launch)
client_test(poe2companion poe2companion reload)
client_test(inspect retinue-inspect daemon $<TARGET_FILE:retinue-daemon> $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}")
set_tests_properties(inspect-daemon PROPERTIES ENVIRONMENT "RETINUE_WARFRAME_FEED=http://127.0.0.1:1")
foreach(scenario IN ITEMS archive resources scripts process events compatibility poe_snapshot memory
    game_ui weapon combat gep)
  client_test(inspect retinue-inspect ${scenario})
endforeach()
client_test(wfcompanion wfcompanion companion $<TARGET_FILE:retinue-daemon>
  $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}")
add_test(NAME wfcompanion-stock COMMAND Python3::Interpreter -B
  "${CMAKE_CURRENT_SOURCE_DIR}/daemon/producer.py" $<TARGET_FILE:retinue-daemon>
  $<TARGET_FILE:retinue> "${Protobuf_PROTOC_EXECUTABLE}" $<TARGET_FILE:wfcompanion>)
set_tests_properties(wfcompanion-stock PROPERTIES TIMEOUT 40 LABELS wfcompanion
  ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/inspect" RESOURCE_LOCK fixture_game)
client_test(wfcompanion wfcompanion previews)
client_test(wfcompanion wfcompanion recognition)
set_tests_properties(wfcompanion-recognition PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(inspect-process PROPERTIES ENVIRONMENT "TEST_GAME_DIR=${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(wfcompanion-companion PROPERTIES ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/inspect")
set_tests_properties(inspect-process inspect-poe_snapshot inspect-weapon inspect-gep wfcompanion-companion
  PROPERTIES RESOURCE_LOCK fixture_game)

add_executable(wayland-check wayland/wayland.cpp)
target_link_libraries(wayland-check PRIVATE retinue_wayland PkgConfig::WAYLAND)
target_link_options(wayland-check PRIVATE LINKER:--wrap=wl_proxy_add_listener)

add_executable(game-input-check session/game_input.cpp)
target_link_libraries(game-input-check PRIVATE retinue_game_input retinue_tasks PkgConfig::GAME_KEYS)
add_executable(warframe-host-check wfcompanion/desktop.cpp)
target_link_libraries(warframe-host-check PRIVATE wf_presentation PkgConfig::XCB)

add_executable(interaction-check)
retinue_views(interaction-check wayland/interaction.view.cpp)
target_link_libraries(interaction-check PRIVATE retinue_wayland PkgConfig::WAYLAND)
client_protocol(interaction-check fake-input plasma-wayland-protocols/fake-input)
target_include_directories(interaction-check PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/interaction-check.desktop" CONTENT
"[Desktop Entry]
Type=Application
Name=Retinue isolated interaction check
Exec=\"$<TARGET_FILE:interaction-check>\"
NoDisplay=true
X-KDE-Wayland-Interfaces=org_kde_kwin_fake_input;
")
