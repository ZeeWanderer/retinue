find_package(Taskflow CONFIG REQUIRED)
add_library(retinue_compute STATIC)
target_sources(retinue_compute
  PUBLIC FILE_SET CXX_MODULES FILES graph.cppm
  PRIVATE executor.cpp)
target_link_libraries(retinue_compute PUBLIC retinue_result PRIVATE Taskflow::Taskflow Threads::Threads)
target_compile_definitions(retinue_compute PRIVATE TF_DISABLE_EXCEPTION_HANDLING)
