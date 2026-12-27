include("${VCPKG_ROOT_DIR}/triplets/x64-linux.cmake")

set(X_VCPKG_FORCE_VCPKG_WAYLAND_LIBRARIES ON)
set(X_VCPKG_FORCE_VCPKG_X_LIBRARIES ON)
set(VCPKG_BUILD_TYPE release)

if(PORT STREQUAL "libwebsockets")
  # Link the libuv adapter into the static library, not a runtime plugin.
  list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS -DLWS_WITH_EVLIB_PLUGINS=OFF)
endif()
