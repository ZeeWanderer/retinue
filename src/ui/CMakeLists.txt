add_library(retinue_ui STATIC)
target_sources(retinue_ui
  PUBLIC FILE_SET CXX_MODULES FILES
    observation.cppm program.cppm composition.cppm views.cppm layout.cppm scroll.cppm
    edit.cppm input.cppm surface.cppm canvas.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES field_p.cppm
  PRIVATE measure.cpp layout.cpp routes.cpp motion.cpp)
target_link_libraries(retinue_ui PUBLIC retinue_paint retinue_ui_dialect)
