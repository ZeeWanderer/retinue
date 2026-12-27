add_library(retinue_arc_status STATIC)
target_sources(retinue_arc_status PUBLIC FILE_SET CXX_MODULES FILES status.cppm)
target_link_libraries(retinue_arc_status PUBLIC retinue_launch PRIVATE yyjson::yyjson)

add_executable(arccompanion main.cpp)
target_compile_definitions(arccompanion PRIVATE RETINUE_VERSION="${PROJECT_VERSION}")
target_link_libraries(arccompanion PRIVATE retinue_arguments retinue_arc_status)
install(TARGETS arccompanion RUNTIME DESTINATION bin COMPONENT arccompanion)
