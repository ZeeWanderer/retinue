pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET GLOBAL wayland-client>=1.22 wayland-cursor)
pkg_check_modules(XKB REQUIRED IMPORTED_TARGET xkbcommon)
find_program(wayland_scanner wayland-scanner
  PATHS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/wayland"
  REQUIRED NO_DEFAULT_PATH)

add_library(retinue_wayland STATIC)
target_sources(retinue_wayland
  PUBLIC FILE_SET CXX_MODULES FILES wayland.cppm
  PRIVATE FILE_SET internals TYPE CXX_MODULES FILES seat_p.cppm clipboard_p.cppm
  PRIVATE window.cpp)
target_link_libraries(retinue_wayland
  PUBLIC retinue_session PRIVATE PkgConfig::WAYLAND PkgConfig::XKB)
target_include_directories(retinue_wayland PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

function(client_protocol target name path)
  set(xml "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${path}.xml")
  set(out "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  add_custom_command(OUTPUT "${out}.h" "${out}.c"
    COMMAND "${wayland_scanner}" client-header "${xml}" "${out}.h"
    COMMAND "${wayland_scanner}" private-code "${xml}" "${out}.c"
    DEPENDS "${xml}" "${wayland_scanner}" VERBATIM)
  target_sources(${target} PRIVATE "${out}.c" "${out}.h")
endfunction()

client_protocol(retinue_wayland shell wayland-protocols/stable/xdg-shell/xdg-shell)
client_protocol(retinue_wayland viewporter wayland-protocols/stable/viewporter/viewporter)
client_protocol(retinue_wayland fractional wayland-protocols/staging/fractional-scale/fractional-scale-v1)
client_protocol(retinue_wayland layer wlr-protocols/wlr-layer-shell-unstable-v1)
client_protocol(retinue_wayland text-input wayland-protocols/unstable/text-input/text-input-unstable-v3)
client_protocol(retinue_wayland cursor-shape wayland-protocols/staging/cursor-shape/cursor-shape-v1)
client_protocol(retinue_wayland tablet wayland-protocols/stable/tablet/tablet-v2)
