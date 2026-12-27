find_package(re2 CONFIG REQUIRED)
find_package(md4c CONFIG REQUIRED)
add_library(poe2_session STATIC)
target_sources(poe2_session PUBLIC FILE_SET CXX_MODULES FILES
  observation.cppm client.cppm workspace.cppm preferences.cppm ledger.cppm
  trade.cppm journal.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES document_p.cppm
  PRIVATE observation.cpp client.cpp workspace.cpp folders.cpp
    preferences.cpp ledger.cpp trade.cpp budget.cpp exchange.cpp journal.cpp)
target_include_directories(poe2_session SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_compile_definitions(poe2_session PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(poe2_session PUBLIC retinue_companion retinue_poe2 retinue_tasks retinue_game_input
  PRIVATE yyjson::yyjson re2::re2)
add_library(poe2_presentation STATIC)
target_sources(poe2_presentation PUBLIC FILE_SET CXX_MODULES FILES
  presentation.cppm overlay.cppm host.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES
    views/item_style_p.cppm
    views/panel_style_p.cppm
    views/skeleton_p.cppm
  PRIVATE notes.cpp wheel.cpp
    replies.cpp tutorial.cpp settings.cpp model.cpp library.cpp alerts.cpp inbox.cpp stash.cpp hud.cpp presentation.cpp
    currencies.cpp views.cpp host.cpp handoff.cpp preview.cpp)
retinue_views(poe2_presentation views/form_p.view.cppm COMPONENTS
  views/auxiliary_p.view.cppm
  views/choices_p.view.cppm
  views/comparison_p.view.cppm
  views/estimate_factors_p.view.cppm
  views/estimate_p.view.cppm
  views/evaluate_p.view.cppm
  views/exchange_quote_p.view.cppm
  views/filters_p.view.cppm
  views/floating_panel_p.view.cppm
  views/folder_picker_p.view.cppm
  views/inbox_p.view.cppm
  views/item_body_p.view.cppm
  views/item_title_p.view.cppm
  views/variant_choices_p.view.cppm
  views/action_feedback_p.view.cppm
  views/listing_notices_p.view.cppm
  views/listing_price_p.view.cppm
  views/listing_row_p.view.cppm
  views/exchange_row_p.view.cppm
  views/listings_p.view.cppm
  views/market_p.view.cppm
  views/note_content_p.view.cppm
  views/notes_p.view.cppm
  views/offer_details_p.view.cppm
  views/offer_manager_p.view.cppm
  views/offer_preferences_p.view.cppm
  views/offer_row_p.view.cppm
  views/offer_sounds_p.view.cppm
  views/whispers_p.view.cppm
  views/replies_p.view.cppm
  views/trade_history_p.view.cppm
  views/session_recap_p.view.cppm
  views/option_menu_p.view.cppm
  views/shortcuts_p.view.cppm
  views/profiles_p.view.cppm
  views/warning_row_p.view.cppm
  views/waystone_modifiers_p.view.cppm
  views/warnings_p.view.cppm
  views/default_filter_p.view.cppm
  views/current_filters_p.view.cppm
  views/preferences_p.view.cppm
  views/preset_bar_p.view.cppm
  views/entry_order_p.view.cppm
  views/presets_p.view.cppm
  views/range_input_p.view.cppm
  views/root_p.view.cppm
  views/game_hud_p.view.cppm
  views/mini_recap_p.view.cppm
  views/afk_recap_p.view.cppm
  views/tutorial_tip_p.view.cppm
  views/saved_searches_p.view.cppm
  views/search_editor_p.view.cppm
  views/search_p.view.cppm
  views/stat_group_p.view.cppm
  views/usage_p.view.cppm
  views/wheel_p.view.cppm
  views/window_title_p.view.cppm)
target_link_libraries(poe2_presentation PUBLIC poe2_session retinue_wayland retinue_artwork PRIVATE md4c::md4c re2::re2 retinue_preview retinue_desktop retinue_document yyjson::yyjson)
add_executable(poe2companion main.cpp)
target_link_libraries(poe2companion PRIVATE retinue_arguments retinue_document poe2_presentation)
install(TARGETS poe2companion RUNTIME DESTINATION bin COMPONENT poe2companion)
set(market_alerts "${PROJECT_SOURCE_DIR}/tools/poe2-live/extension")
install(FILES
  "${market_alerts}/manifest.json"
  "${market_alerts}/background.js"
  "${market_alerts}/watch.js"
  DESTINATION share/retinue/games/poe2/market-alerts COMPONENT poe2companion)
set(poe2_art "${PROJECT_SOURCE_DIR}/assets/poe2/overlay")
file(GLOB panel_frames CONFIGURE_DEPENDS RELATIVE "${poe2_art}/frames" "${poe2_art}/frames/*.png")
list(APPEND panel_frames refresh.svg estimate-help.svg estimate-approximation.svg search-error.svg)
set(icons "")
foreach(frame IN LISTS panel_frames)
  retinue_art(poe2companion "assets/poe2/overlay/frames/${frame}" "poe2/frames/${frame}")
  list(APPEND icons "poe2/frames/${frame}")
endforeach()
function(poe2_template name output color)
  retinue_art(poe2companion "assets/poe2/overlay/frames/${name}.svg" "poe2/frames/${output}.svg" COLOR "${color}")
  set(icons ${icons} "poe2/frames/${output}.svg" PARENT_SCOPE)
endfunction()
poe2_template(profile-radio profile-radio "#9F9D8A")
poe2_template(profile-radio-selected profile-radio-selected "#FFE3C7")
foreach(side IN ITEMS left right)
  poe2_template(search-${side} search-${side}-idle "#766D4E")
  poe2_template(search-${side} search-${side}-highlight "#FFE3C7")
endforeach()
retinue_catalog(poe2companion poe2_presentation poe2/frames ${icons})
foreach(font IN ITEMS Lato-Semibold.ttf Lato-Bold.ttf Lato-Regular.ttf Fontin-SmallCaps.ttf)
  configure_file("${poe2_art}/${font}" "${PROJECT_BINARY_DIR}/share/retinue/poe2/${font}" COPYONLY)
  install(FILES "${poe2_art}/${font}" DESTINATION share/retinue/poe2 COMPONENT poe2companion)
endforeach()
install(FILES "${poe2_art}/Fontin-NOTICE.txt" "${poe2_art}/Lato-OFL.txt"
  DESTINATION share/licenses/fonts COMPONENT poe2companion)
