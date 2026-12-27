#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mkdir -p "$root/_build"
fixture="$(mktemp -d "$root/_build/build-test.XXXXXX")"
trap 'rm -rf "$fixture"' EXIT
fail() { printf 'build: %s\n' "$*" >&2; exit 1; }

# A compiler can change behind a stable PATH entry without touching the project.
repo="$fixture/clients"
mkdir -p "$repo/scripts" "$repo/cmake/triplets" "$repo/bin" "$repo/vcpkg/scripts/buildsystems"
cp "$root/scripts/build-clients" "$root/scripts/recover-modules.py" "$repo/scripts/"
cp "$root/CMakePresets.json" "$repo/"
touch "$repo/cmake/triplets/test.cmake" "$repo/vcpkg/scripts/buildsystems/vcpkg.cmake"
printf '%s\n' 'cmake_minimum_required(VERSION 3.30)' 'project(Check LANGUAGES CXX)' \
    'add_executable(client main.cpp)' 'target_compile_features(client PRIVATE cxx_std_23)' \
    'target_sources(client PRIVATE FILE_SET CXX_MODULES FILES a.cppm b.cppm)' > "$repo/CMakeLists.txt"
printf 'export module a;\nexport int answer() { return 0; }\n' > "$repo/a.cppm"
printf 'export module b;\nexport import a;\n' > "$repo/b.cppm"
printf 'import b;\nint main() { return answer(); }\n' > "$repo/main.cpp"
for version in 1 2; do
    printf '#!/bin/bash\nexec "%s" "$@"\n' "$(command -v clang++)" > "$repo/bin/driver$version"
    chmod +x "$repo/bin/driver$version"
done
build() {
    VCPKG_ROOT="$repo/vcpkg" PATH="$repo/bin:$PATH" "$repo/scripts/build-clients" release client
}
ln -s driver1 "$repo/bin/clang++"
build
tree="$repo/_build/cxx/release"
[[ -x "$tree/client" && -s "$tree/compile_commands.json" ]] || fail 'missing build or command database'
original=$(stat -c '%y' "$tree/client")
build
[[ "$(stat -c '%y' "$tree/client")" == "$original" ]] || fail 'no-op build relinked'
isolated() {
    VCPKG_ROOT="$repo/vcpkg" PATH="$repo/bin:$PATH" "$repo/scripts/build-clients" release --isolated "$1" client
}
isolated "$fixture/frozen"
[[ -x "$fixture/frozen/client" && "$(stat -c '%y' "$tree/client")" == "$original" ]] || fail 'isolated build touched release'
if isolated "$tree" > "$fixture/reuse.log" 2>&1; then fail 'isolated build reused an existing directory'; fi
# Simulate an interrupted invocation. The next build must check the final
# graph even when its first pass reported success. Subsequent runs are normal.
printf 'not valid C++\n' > "$repo/main.cpp"
if build > "$fixture/failure.log" 2>&1; then fail 'broken client built'; fi
[[ -f "$tree/.build-in-progress" ]] || fail 'failed build lost recovery state'
printf 'import b;\nint main() { return answer(); }\n' > "$repo/main.cpp"
build > "$fixture/recovery.log"
[[ ! -e "$tree/.build-in-progress" ]] || fail 'completed build retained recovery state'
grep -q 'ninja: no work to do' "$fixture/recovery.log" || fail 'recovery did not recheck final inputs'
objects="$tree/CMakeFiles/client.dir"
touch "$objects/a.pcm" "$tree/.build-in-progress"
python3 "$repo/scripts/recover-modules.py" "$tree"
[[ "$objects/main.cpp.o.modmap" -nt "$objects/main.cpp.o" ]] || fail 'stale transitive module consumer'
[[ ! "$objects/a.cppm.o.modmap" -nt "$objects/a.cppm.o" ]] || fail 'unaffected module invalidated'
build
original=$(stat -c '%y' "$tree/client")
TZ=UTC9 build > "$fixture/resumed.log"
[[ $(grep -c 'ninja: no work to do' "$fixture/resumed.log") == 1 ]] || fail 'ordinary build repeated'
[[ "$(stat -c '%y' "$tree/client")" == "$original" ]] || fail 'timezone change invalidated release'
sed -i 's/"outputOnFailure": true/"outputOnFailure": false/g; s/"Debug"/"Release"/' "$repo/CMakePresets.json"
build
[[ "$(stat -c '%y' "$tree/client")" == "$original" ]] || fail 'unrelated preset edit invalidated release'
sed -i 's/"CMAKE_BUILD_TYPE": "Release"/"CMAKE_BUILD_TYPE": "RelWithDebInfo"/' "$repo/CMakePresets.json"
build
grep -q '^CMAKE_BUILD_TYPE:STRING=RelWithDebInfo$' "$tree/CMakeCache.txt" || fail 'selected preset change missed'
original=$(stat -c %y "$tree/client")
ln -sfn driver2 "$repo/bin/clang++"
build
[[ "$(stat -c '%y' "$tree/client")" != "$original" ]] || fail 'compiler update reused old objects'
original=$(stat -c '%y' "$tree/client")
rm "$tree/CMakeFiles/rules.ninja"
build
[[ -s "$tree/CMakeFiles/rules.ninja" && -x "$tree/client" ]] || fail 'incomplete Ninja tree did not recover'
[[ "$(stat -c '%y' "$tree/client")" != "$original" ]] || fail 'incomplete tree retained stale objects'

python3 "$root/scripts/tests/bridge.py" "$fixture/bridge"
printf 'build checks passed\n'
