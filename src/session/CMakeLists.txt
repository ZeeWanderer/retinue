find_package(lexy CONFIG REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET GLOBAL xcb)
pkg_check_modules(GAME_KEYS REQUIRED IMPORTED_TARGET GLOBAL xcb xcb-xtest xcb-xfixes)

add_library(retinue_system STATIC)
target_sources(retinue_system PUBLIC FILE_SET CXX_MODULES FILES
  files.cppm loop.cppm process.cppm inbox.cppm tool.cppm runtime.cppm signals.cppm paths.cppm
  settings.cppm xdg.cppm journal.cppm locations.cppm PRIVATE settings.cpp)
target_link_libraries(retinue_system PUBLIC retinue_result Threads::Threads)

add_library(retinue_executable STATIC)
target_sources(retinue_executable PUBLIC FILE_SET CXX_MODULES FILES executable.cppm)
target_link_libraries(retinue_executable PUBLIC retinue_result PRIVATE BLAKE3::blake3)

add_library(retinue_tasks STATIC)
target_sources(retinue_tasks PUBLIC FILE_SET CXX_MODULES FILES operation.cppm browser.cppm)
target_link_libraries(retinue_tasks PUBLIC retinue_compute retinue_system)

add_library(retinue_session STATIC)
target_sources(retinue_session PUBLIC FILE_SET CXX_MODULES FILES pump.cppm controls.cppm)
target_link_libraries(retinue_session PUBLIC retinue_ui retinue_tasks)

add_library(retinue_preview STATIC)
target_sources(retinue_preview PUBLIC FILE_SET CXX_MODULES FILES preview.cppm
  PRIVATE preview.cpp)
target_link_libraries(retinue_preview PUBLIC retinue_ui PRIVATE retinue_system yyjson::yyjson)

add_library(retinue_companion STATIC)
target_sources(retinue_companion PUBLIC FILE_SET CXX_MODULES FILES service.cppm)
target_link_libraries(retinue_companion PUBLIC retinue_protocol)

add_library(retinue_artwork STATIC)
target_sources(retinue_artwork PUBLIC FILE_SET CXX_MODULES FILES pictures.cppm artwork.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES thumbnails_p.cppm
  PRIVATE pictures.cpp artwork.cpp)
target_include_directories(retinue_artwork SYSTEM PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_link_libraries(retinue_artwork PUBLIC retinue_session retinue_protocol PRIVATE retinue_companion)

add_library(retinue_launch STATIC)
target_sources(retinue_launch
  PUBLIC FILE_SET CXX_MODULES FILES launch.cppm
  PRIVATE checkpoint.cpp launch.cpp steam.cpp steam_setup.cpp)
target_link_libraries(retinue_launch PUBLIC retinue_system
  PRIVATE retinue_executable BLAKE3::blake3 yyjson::yyjson foonathan::lexy Threads::Threads)

add_library(retinue_game_input STATIC)
target_sources(retinue_game_input PUBLIC FILE_SET CXX_MODULES FILES game_input.cppm
  PRIVATE game_input.cpp)
target_link_libraries(retinue_game_input PUBLIC retinue_system PRIVATE PkgConfig::GAME_KEYS)

add_library(retinue_desktop STATIC)
target_sources(retinue_desktop PUBLIC FILE_SET CXX_MODULES FILES desktop.cppm
  PRIVATE activation.cpp shortcut.cpp)
target_link_libraries(retinue_desktop PUBLIC retinue_system PRIVATE retinue_launch PkgConfig::DBUS PkgConfig::XCB)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_library(retinue_game STATIC)
target_sources(retinue_game PUBLIC FILE_SET CXX_MODULES FILES game.cppm installation.cppm
  observation.cppm recording.cppm PRIVATE game.cpp observation.cpp)
target_link_libraries(retinue_game PUBLIC retinue_launch PRIVATE OpenSSL::Crypto)

add_library(retinue_capture STATIC)
target_sources(retinue_capture PUBLIC FILE_SET CXX_MODULES FILES capture.cppm PRIVATE capture.cpp)
target_link_libraries(retinue_capture PUBLIC retinue_desktop retinue_paint PRIVATE PkgConfig::DBUS)
