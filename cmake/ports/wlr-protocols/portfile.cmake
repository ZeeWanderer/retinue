vcpkg_from_github(
    OUT_SOURCE_PATH source
    REPO swaywm/wlr-protocols
    REF b010a03648b88d143236de193bddbfea0c08bc84
    SHA512 05c42d5e30e557f507d3b7a46ac2a830f56b5ea1588620fea7bb00800cc2a25b8b6d4d62abcb3473a75a8320f9fb3cabe355896efdedb31a8238d94409e493c0)

set(protocol "${source}/unstable/wlr-layer-shell-unstable-v1.xml")
set(VCPKG_POLICY_EMPTY_INCLUDE_FOLDER enabled)
file(INSTALL "${protocol}" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
# wayland-scanner emits the XML argument name verbatim in its inline C API.
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/${PORT}/wlr-layer-shell-unstable-v1.xml"
    "arg name=\"namespace\"" "arg name=\"layer_namespace\"")
# This upstream distributes its license inside each protocol.
vcpkg_install_copyright(FILE_LIST "${protocol}")
