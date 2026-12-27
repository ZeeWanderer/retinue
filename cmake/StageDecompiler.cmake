# Cargo's depfile names its shared release executable. Ninja owns only the
# copy inside this preset, so cleaning one preset cannot break the other.
file(READ "${source}.d" deps)
string(REPLACE "${source}:" "${destination}:" deps "${deps}")
file(COPY_FILE "${source}" "${destination}" ONLY_IF_DIFFERENT)
file(WRITE "${destination}.d" "${deps}")
