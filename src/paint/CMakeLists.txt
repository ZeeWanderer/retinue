find_package(harfbuzz CONFIG REQUIRED)
find_package(SheenBidi CONFIG REQUIRED)
find_package(NanoSVG CONFIG REQUIRED)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)
pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
# The port's CMake target omits the release-only archive in a Debug client.
pkg_check_modules(UNIBREAK REQUIRED IMPORTED_TARGET libunibreak)
add_library(retinue_paint STATIC)
target_sources(retinue_paint
  PUBLIC FILE_SET CXX_MODULES FILES
    geometry.cppm media.cppm scene.cppm damage.cppm raster.cppm pixels.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES
    compiler_p.cppm products_p.cppm stamps_p.cppm run_masks_p.cppm coverage_p.cppm text_batches_p.cppm
  PRIVATE blend.cpp changes.cpp resources.cpp symbols.cpp text.cpp png.cpp)
target_link_libraries(retinue_paint
  PUBLIC retinue_compute
  PRIVATE blend2d::blend2d NanoSVG::nanosvg PkgConfig::PIXMAN PkgConfig::FONTCONFIG
          harfbuzz::harfbuzz SheenBidi::SheenBidi PkgConfig::UNIBREAK WebP::webpdecoder)
