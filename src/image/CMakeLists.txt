add_library(retinue_image STATIC)
target_sources(retinue_image PUBLIC FILE_SET CXX_MODULES FILES
  pe.cppm pattern.cppm checks.cppm x64.cppm evidence.cppm)
find_package(zydis CONFIG REQUIRED)
target_link_libraries(retinue_image PUBLIC retinue_system Zydis::Zydis)
