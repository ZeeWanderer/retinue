# Tests

C++ tests follow the subsystem names in `src/`. CTest registers their suites in
[CMakeLists.txt](CMakeLists.txt) alongside the Python integration tests.

- `fixtures/`: shared, read-only inputs.
- `support/`: test helpers and the doctest entry point.
- `installation/`: isolated checks of built and installed clients.
- `daemon/`: private service fixtures and cross-application scenarios.

See [testing](../docs/developer/testing.md) for commands and coverage.
