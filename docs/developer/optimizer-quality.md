# Optimizer Quality

A faster frame does not prove that a particular decision helped. Compare legal alternatives on the same input and check the output independently of timing.

## Correctness

Run `make test-frame-physical` to exercise the [physical planner](../../crates/retinue-frame/src/physical.rs) and the three application hosts. The checks cover demanded versus culled producers, resource lifetimes, and repair on rotating backing buffers. Compare repaired frames with a fresh render of the same scene; check untouched regions and input targets separately. Old renderer pixels are not the specification.

## Measuring Alternatives

| Question | Command | What to compare |
| --- | --- | --- |
| Does keeping an isolated group pay off? | `make bench-frame-lab-products BENCH_OUTPUT=reports/products` | Direct issue versus reuse, including construction and the cost under memory pressure. |
| Where does the Evaluate frame spend its time? | `make bench-frame-physical BENCH_OUTPUT=reports/phases` | Preparation, dispatch and completion on the same input. |
| Does using a prepared text resource help? | `make bench-frame-lab-deferred-text BENCH_OUTPUT=reports/text` | Direct glyphs, first-use construction and preparation after presentation. |
| Does a change reach the desktop user? | `make bench-frame-desktop-scroll FRAME_CONTROL=/path/to/baseline/wfgui BENCH_OUTPUT=reports/scroll` | Two release executables under the same compositor and scroll input. Use a fresh output directory. |

Use independent process runs, alternate their order, and keep cold frames separate from steady state. Report frame latency through native completion, CPU time and resident memory separately. Measurements of one producer do not establish a whole-frame speedup. The [benchmark guide](../../tools/benchmarks/README.md) describes the timing boundaries and fixtures.
