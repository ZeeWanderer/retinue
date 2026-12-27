add_library(retinue_tools STATIC)
target_sources(retinue_tools PUBLIC FILE_SET CXX_MODULES FILES operations.cppm output.cppm builds.cppm search.cppm
  PRIVATE operations.cpp exile.cpp)
target_link_libraries(retinue_tools PUBLIC retinue_protocol retinue_document)
