# Testing

Start with the changed behavior. Correctness, desktop integration and timings
are separate checks. Select a preset explicitly when comparing a test with
a running executable.

```bash
make test-unit AREA=poe2companion PRESET=release
make test-service PRESET=release CTEST_ARGS='-R service-world'
make test-product PRESET=debug
```

`make test-clients` excludes service tests. `make test-service` selects
them. `make test-product` runs the complete CTest product suite; use
`ctest --preset release -N` to list names after building. For a single
failure, repeat it alone before widening the run. Keep captures and temporary
databases separate from read-only fixtures.

## Integration

- `make test-clients CTEST_ARGS='-R "paint|retinue_worker_contract"'` checks the renderer and compares Blend2D's native workers with Retinue's batch executor.
- `make test-service-systemd` checks the managed socket and worker lifecycle in an isolated environment. It needs a working user manager.
- `make test-input` and `make test-wayland` exercise host behavior. They require the virtual display and test desktop tools used by [the scripts](../../scripts/tests).
- `make test-build` and `make test-staging` check build and installation rules.
- `make test-release` compares both archives with a clean release installation and runs its entry points under `qemu-x86_64`. It does not replace your local installation or restart clients.
- `make test-tools` runs the Python tests. `make test-docs` checks the reference generator. `make docs` also validates rendered links and navigation.

The browser integration test uses Chromium. `RETINUE_TEST_CHROMIUM` selects
the executable and `RETINUE_TEST_EXTENSION` selects the installed Market
alerts extension directory. Check skipped tests explicitly.

## Acceptance

Run `make check` for formatting, product, tooling and release coverage. Use
[preview images](../../tools/ui-reference/README.md) to inspect layout at several
sizes and scales. A valid preview cannot establish focus behavior in a game,
availability of a signed-in service or survival across a real update. Record
those checks separately. For elapsed time use [benchmarks](../../tools/benchmarks/README.md),
not the duration of a CTest process.
