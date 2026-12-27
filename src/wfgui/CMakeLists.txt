add_library(wfgui_domain STATIC)
target_sources(wfgui_domain PUBLIC FILE_SET CXX_MODULES FILES
  domain/preferences.cppm domain/session.cppm shell/navigation.cppm collection/catalog.cppm
  PRIVATE domain/preferences.cpp domain/session.cpp collection/catalog.cpp)
target_link_libraries(wfgui_domain PUBLIC retinue_tasks retinue_companion PRIVATE retinue_document retinue_artwork)

pkg_check_modules(DESKTOP_KEYS REQUIRED IMPORTED_TARGET xkbcommon)
add_library(wfgui_presentation STATIC)
target_sources(wfgui_presentation PUBLIC FILE_SET CXX_MODULES FILES
  app.cppm shell/model.cppm collection/model.cppm builds/model.cppm rail/alerts.cppm market/lookup.cppm market/orders.cppm
  PRIVATE FILE_SET planner TYPE CXX_MODULES FILES builds/snapshot_p.cppm
  PRIVATE shell/model.cpp collection/actions.cpp collection/filters.cpp builds/model.cpp
          builds/analysis.cpp builds/slots.cpp rail/alerts.cpp
          market/lookup.cpp market/orders.cpp market/desk.cpp market/batch.cpp views.cpp)
retinue_views(wfgui_presentation shell/style_p.view.cppm COMPONENTS
  market/toolbar_p.view.cppm market/picker_p.view.cppm market/review_p.view.cppm
  shell/root_p.view.cppm shell/workspace_p.view.cppm shell/title_p.view.cppm shell/sidebar_p.view.cppm
  shell/item_menu_p.view.cppm shell/settings_p.view.cppm shell/search_p.view.cppm
  shell/cache_storage_p.view.cppm shell/storage_p.view.cppm shell/confirm_cleanup_p.view.cppm
  collection/page_p.view.cppm collection/toolbar_p.view.cppm collection/progress_p.view.cppm
  collection/order_menu_p.view.cppm collection/filter_menu_p.view.cppm collection/category_tabs_p.view.cppm
  collection/equipment_p.view.cppm collection/part_p.view.cppm collection/mastery_p.view.cppm
  collection/set_part_p.view.cppm collection/stock_p.view.cppm
  collection/relic_p.view.cppm collection/drop_p.view.cppm
  rail/rail_p.view.cppm rail/activity_p.view.cppm rail/timers_p.view.cppm rail/missions_p.view.cppm
  rail/alert_menu_p.view.cppm rail/alert_rules_p.view.cppm
  market/search_p.view.cppm market/book_p.view.cppm market/offer_p.view.cppm
  market/order_p.view.cppm market/account_p.view.cppm market/editor_p.view.cppm
  builds/planner_p.view.cppm builds/member_p.view.cppm builds/build_picker_p.view.cppm builds/build_item_p.view.cppm
  builds/mod_card_p.view.cppm builds/card_overlay_p.view.cppm builds/arcane_card_p.view.cppm
  builds/card_face_p.view.cppm builds/upgrade_slot_p.view.cppm builds/build_statistics_p.view.cppm
  builds/build_groups_p.view.cppm builds/build_editor_p.view.cppm builds/build_equipment_p.view.cppm
  builds/build_discover_p.view.cppm builds/build_options_p.view.cppm builds/build_plan_p.view.cppm)
target_link_libraries(wfgui_presentation PUBLIC wfgui_domain retinue_wayland retinue_artwork
  PRIVATE retinue_launch yyjson::yyjson PkgConfig::DESKTOP_KEYS)
add_library(wfgui_examples STATIC)
target_sources(wfgui_examples PUBLIC FILE_SET CXX_MODULES FILES examples.cppm)
target_link_libraries(wfgui_examples PUBLIC wfgui_presentation)

add_executable(wfgui main.cpp)
target_sources(wfgui PRIVATE FILE_SET CXX_MODULES FILES capture.cppm)
target_link_libraries(wfgui PRIVATE wfgui_examples retinue_arguments retinue_preview yyjson::yyjson)
install(TARGETS wfgui RUNTIME DESTINATION bin COMPONENT wfgui)

set(icons ${warframe_icons})
foreach(name IN ITEMS unvaulted forma)
  retinue_art(wfgui "assets/warframe/overlay/${name}.png" "warframe/${name}.png" EDGE 128)
  list(APPEND icons "warframe/${name}.png")
endforeach()

set(resources "assets/wfgui")
foreach(folder IN ITEMS ui activity categories market arcane-frames mod-frames mod-slots polarities)
  file(GLOB files CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}/${resources}"
    "${PROJECT_SOURCE_DIR}/${resources}/${folder}/*.png"
    "${PROJECT_SOURCE_DIR}/${resources}/${folder}/*.svg")
  foreach(icon IN LISTS files)
    unset(size)
    if(icon MATCHES "^(ui/(mastery_easy|favorite)|activity/cetus|categories/melee|mod-slots/exilus)[.]png$")
      set(size EDGE 128)
    endif()
    retinue_art(wfgui "${resources}/${icon}" "wfgui/${icon}" ${size})
    list(APPEND icons "wfgui/${icon}")
  endforeach()
endforeach()
retinue_art(wfgui "${resources}/app/wfgui.svg" "wfgui/app/wfgui.svg")
foreach(edge IN ITEMS 16 24 32 48 64 128 256 512)
  retinue_art(wfgui "${resources}/app/wfgui.svg" "wfgui/app/wfgui-${edge}.png" EDGE ${edge})
endforeach()
retinue_catalog(wfgui wfgui_presentation wfgui ${icons})
install(FILES "${PROJECT_SOURCE_DIR}/${resources}/Lucide-LICENSE.txt"
  "${PROJECT_SOURCE_DIR}/${resources}/SVG-Repo-LICENSE.txt" DESTINATION share/licenses/wfgui COMPONENT wfgui)
