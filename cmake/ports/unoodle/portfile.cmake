vcpkg_download_distfile(archive
    URLS "https://static.crates.io/crates/oozextract/oozextract-${VERSION}.crate"
    FILENAME "oozextract-${VERSION}.crate"
    SHA512 ff01cb2a5693fe4ca67cb62c18166dcbc9eb9ec97d04ea5f11aa0cf4bdd0b804f2b507458ce5ff6c954d7d158de962af3bd1a6628ce915eea51d720eaa43cf26)
vcpkg_extract_source_archive(source ARCHIVE "${archive}")

# An upstream binary with its own lockfile, even in a nested build tree.
file(APPEND "${source}/Cargo.toml" "\n[workspace]\n")
find_program(CARGO cargo REQUIRED)
set(target x86_64-unknown-linux-gnu)
vcpkg_execute_required_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=RUSTC_WRAPPER --unset=RUSTC_WORKSPACE_WRAPPER
        "CARGO_TARGET_DIR=${CURRENT_BUILDTREES_DIR}/cargo" CARGO_PROFILE_RELEASE_STRIP=true
        "${CARGO}" build --locked --release --target "${target}" --features cli --bin unoodle
    WORKING_DIRECTORY "${source}"
    LOGNAME "build-${TARGET_TRIPLET}")
file(INSTALL "${CURRENT_BUILDTREES_DIR}/cargo/${target}/release/unoodle"
    DESTINATION "${CURRENT_PACKAGES_DIR}/tools/${PORT}" TYPE PROGRAM)
file(INSTALL "${archive}" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${CMAKE_CURRENT_LIST_DIR}/copyright")
set(VCPKG_POLICY_EMPTY_INCLUDE_FOLDER enabled)
