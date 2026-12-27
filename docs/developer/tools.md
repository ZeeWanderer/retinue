# Inspection tools

`retinue-inspect` owns read-only diagnostics. Its entry points group checks
by game and by source: installed files, live observations, existing reports
or recordings. Start with [Inspect games](../wfinspect.md). A static check
does not establish that a feature worked in a running session.

## External helpers

The [Inspect build](../../src/inspect/CMakeLists.txt) packages two standalone
executables. Neither runs inside a game or links into the Retinue client:

- `unoodle` is the CLI from oozextract. The [vcpkg port](../../cmake/ports/unoodle/portfile.cmake) builds the decoder for resource work.
- `wf-luau-decompiler` is a [separate upstream checkout](../../tools/wf-luau-decompiler). [CMake](../../cmake/decompiler.cmake) invokes Cargo on its locked workspace and stages the executable.

Use the installed paths and `retinue-inspect warframe doctor` when checking
a package. A missing helper should be reported as a missing prerequisite, not
an empty result. For the optional analysis workflow see
[report export](../../tools/ghidra/README.md).
