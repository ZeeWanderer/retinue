add_library(wf_observer STATIC)
target_sources(wf_observer PUBLIC FILE_SET CXX_MODULES FILES inventory.cppm stock.cppm
  collector.cppm health.cppm screens.cppm
  panels.cppm commands.cppm client.cppm
  PRIVATE inventory.cpp account.cpp collector.cpp
  health.cpp metadata.cpp
  commands.cpp capture.cpp handoff.cpp
  screens.cpp recognition.cpp relics.cpp ducats.cpp
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES image_p.cppm)
target_compile_definitions(wf_observer PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(wf_observer PUBLIC retinue_warframe retinue_companion retinue_tasks PRIVATE retinue_capture BLAKE3::blake3)
add_library(wf_presentation STATIC)
target_sources(wf_presentation PUBLIC FILE_SET CXX_MODULES FILES
  overlay.cppm views/overlay_model.cppm host.cppm
  PRIVATE projection.cpp views.cpp preview.cpp host.cpp)
retinue_views(wf_presentation views/style_p.view.cppm COMPONENTS
  views/kiosk_p.view.cppm
  views/overlay_view_p.view.cppm
  views/part_slot_p.view.cppm
  views/pulse_p.view.cppm
  views/relic_card_p.view.cppm
  views/relics_view_p.view.cppm
  views/reward_card_p.view.cppm
  views/rewards_p.view.cppm
  views/status_plaque_p.view.cppm
  views/suggestions_p.view.cppm
  views/tooltip_p.view.cppm)
target_link_libraries(wf_presentation PUBLIC wf_observer retinue_wayland retinue_artwork PRIVATE retinue_preview retinue_desktop)
target_compile_definitions(wf_presentation PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
set(icons ${warframe_icons})
foreach(icon IN ITEMS trace close)
  retinue_art(wfcompanion "assets/warframe/overlay/${icon}.png" "warframe/${icon}.png" EDGE 128)
  list(APPEND icons "warframe/${icon}.png")
endforeach()
foreach(part IN ITEMS blueprint barrel receiver chassis neuroptics systems)
  retinue_art(wfcompanion "test/wfcompanion/fixtures/relic-parts/${part}.png" "warframe/preview/${part}.png")
endforeach()
retinue_catalog(wfcompanion wf_presentation warframe ${icons})
add_executable(wfcompanion main.cpp)
target_sources(wfcompanion PRIVATE FILE_SET internals TYPE CXX_MODULES FILES log_p.cppm)
add_dependencies(wfcompanion warframe-debug-bridge)
target_compile_definitions(wfcompanion PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(wfcompanion PRIVATE retinue_arguments wf_presentation)
install(TARGETS wfcompanion RUNTIME DESTINATION bin COMPONENT wfcompanion)
