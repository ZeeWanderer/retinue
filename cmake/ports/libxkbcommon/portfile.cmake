vcpkg_from_github(
    OUT_SOURCE_PATH source
    REPO xkbcommon/libxkbcommon
    REF "xkbcommon-${VERSION}"
    SHA512 e7b17bf1ad7d1ad89df8dc29266c880ea4ae2aa129210c841a137827134547e2cea7034435bfcd8334f102c8042293928a191e91944e0327665b8388bc9556bd)

vcpkg_configure_meson(
    SOURCE_PATH "${source}"
    OPTIONS
        -Denable-x11=false
        -Denable-xkbregistry=false
        -Denable-wayland=false
        -Denable-tools=false
        -Denable-bash-completion=false
        -Dxkb-config-root=/usr/share/X11/xkb
        -Dx-locale-root=/usr/share/X11/locale)
vcpkg_install_meson()
vcpkg_fixup_pkgconfig()
vcpkg_install_copyright(FILE_LIST "${source}/LICENSE")
