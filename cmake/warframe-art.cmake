foreach(file IN ITEMS Roboto-Regular.ttf Roboto-Medium.ttf)
  retinue_art(wfcompanion "assets/fonts/roboto/${file}" "fonts/${file}" SHARED)
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/assets/fonts/roboto/Roboto-LICENSE.txt"
  DESTINATION share/licenses/fonts COMPONENT wfcompanion)
install(FILES "${PROJECT_SOURCE_DIR}/assets/fonts/roboto/Roboto-LICENSE.txt"
  DESTINATION share/licenses/fonts COMPONENT wfgui EXCLUDE_FROM_ALL)

set(warframe_icons "")
foreach(icon IN ITEMS overlay/ducats overlay/platinum overlay/vaulted ui/owned ui/mastered ui/helminth)
  get_filename_component(name "${icon}" NAME)
  retinue_art(wfcompanion "assets/warframe/${icon}.png" "warframe/${name}.png" SHARED)
  list(APPEND warframe_icons "warframe/${name}.png")
endforeach()
