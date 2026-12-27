# Build and development workflows

## Build

Use x86-64 Linux with a recent Clang/LLVM installation including `clang-scan-deps`,
LLD, Clang development headers, libclang-cpp and libLLVM from the same installation.
You need a C++23 standard library, CMake 3.30 or newer, Ninja, Make, Git,
Bash, Python 3, pkg-config and Perl with IPC::Cmd. The Windows debug-output
helper uses Clang with a MinGW-w64 x86-64 SDK; keep `x86_64-w64-mingw32-gcc`
on PATH for SDK discovery.

Install development packages for Wayland client and cursor (Wayland 1.22 or
newer), wayland-scanner, xkbcommon, XCB including XTest and XFixes, D-Bus,
Pixman, Fontconfig and libunibreak. Install the matching protocol data.
A bootstrapped [vcpkg](https://github.com/microsoft/vcpkg) supplies the
[manifest dependencies](../../vcpkg.json). Cargo and a Rust toolchain are
needed for the two [standalone inspection helpers](tools.md), not for linking
the application. Optional ccache stores Blend2D and AsmJit objects under
`.cache/ccache` in the checkout. It does not cache C++ modules or vcpkg ports.
vcpkg reuses built packages from `.cache/vcpkg/archives` unless you set
`VCPKG_DEFAULT_BINARY_CACHE` or `VCPKG_BINARY_SOURCES`.

```bash
git clone --recurse-submodules https://github.com/ZeeWanderer/retinue.git
cd retinue
export VCPKG_ROOT=/absolute/path/to/vcpkg
make prod
./retinue --version
./wfgui --preview foundry.png
```

From an existing checkout run `git submodule update --init --recursive` first.
The first build downloads dependencies and tool sources. For the installed
user service see [installation](../installation.md); building does not install
a systemd unit. Run `./retinue service install` from the desired release prefix.
A service installed from a checkout needs that prefix to remain accessible.

## Select a build

| Target | Effect |
| --- | --- |
| `make` | Build and stage both flavors |
| `make dev` | Debug in `dev/`; root launchers end in d |
| `make prod` | Release in `prod/`; root launchers have no suffix |
| `make prod-wfgui` | Update just the release desktop component |
| `make dev-poe2companion` | Update one debug overlay and its resources |
| `make prod-service` | Update the release daemon and terminal pair |
| `make package` | Install to an empty prefix and produce tar.gz and zip archives under `releases/` |

Use the [Makefile](../../Makefile) for the full component list. Staging checks
the inactive prefix before switching. Root launchers are generated symbolic
links. Edit source, not a staged binary or generated view. Do not remove a
prefix used by an active game or service.

## Build graph and editor

The [build driver](../../scripts/build-clients) selects a [preset](../../CMakePresets.json),
checks compiler and dependency identity, and serializes writers to the build tree.
Ninja schedules independent compilations in parallel. Use
`CMAKE_BUILD_PARALLEL_LEVEL=6 make prod` to limit one invocation on a busy
machine. A compiler or preset change can require a full module rebuild.

Compilation databases are under `_build/cxx/debug/` and `_build/cxx/release/`.
For trailing view blocks see [view lowering](../ui/first-view.md#compilation).
`make format`, `make format-check` and `make tidy` accept a `FILES` selection
for authored source. Run [tests](testing.md) before packaging. To work only
on the website use [the documentation workflow](documentation.md).

## Release profile experiments

Use the ordinary Clang and LLD release for development. Full LTO makes
relinking substantially slower, and a profile needs retraining after edits.
For packaging experiments use fresh directories under ignored `research/`,
not the staged builds. Both options default off. Add `-DRETINUE_FULL_LTO=ON`
to the evaluation build to test full LTO alone or with Clang IR PGO.
Both options cover static Blend2D and its embedded
AsmJit, not the machine code generated at runtime. For PGO, install matching
compiler-rt and `llvm-profdata` alongside Clang:

```bash
p="$PWD/research/profiles"
cmake --preset release -B "$p/gen" -DRETINUE_PGO=GENERATE
cmake --build "$p/gen" --target bench-wfgui bench-wfcompanion bench-poe2companion
python3 scripts/train-pgo.py "$p/gen" "$p/gui.profdata"
cmake --preset release -B "$p/use" -DRETINUE_PGO=USE -DRETINUE_PROFILE="$p/gui.profdata"
cmake --build "$p/use" --target wfgui wfcompanion poe2companion
```

The [trainer](../../scripts/train-pgo.py) gives each offscreen case a private
home, settings directories and `LLVM_PROFILE_FILE`. Training uses atomic
counters across workers; do not time this build. The trainer removes the benchmark's
`main` because it is not the application entry point. Each scenario runs for
the same number of ticks. Within each app, the resulting counts retain their
relative weight. The shared merge gives each app roughly equal total weight.
These are UI workloads, not training data for the daemon or CLI.

For a single client, set `RETINUE_PROFILE` to its individual profile (for
example, `wfgui.profdata` under the printed training directory). Configure
a separate build directory and build only that client and its benchmark.
Shared libraries get recompiled for each distinct profile. Reserve desktop
`foundry-reflow` and `drag-over-grid`, Warframe `scene-change` and `tooltip-toggle`,
and PoE2 `scale-change` and `replacement` for evaluation only.

Keep the adjacent `.identity` file. Rebuild and retrain after source or compiler
changes; use fresh trees for a toolchain change. Replacing a named profile
triggers CMake regeneration and a new digest in the compile flags.
