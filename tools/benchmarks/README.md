# Benchmark workflows

The replay programs measure work from scripted input through frame acceptance.
They don't measure display scanout, network delays or game FPS.
See the [performance history](https://zeewanderer.github.io/retinue/research/benchmarks/)
for published sessions. [Build prerequisites](../../docs/developer/workflows.md#build)
apply to snapshots.

## Choose a workload

```bash
python3 tools/benchmarks/run.py list
python3 tools/benchmarks/run.py desktop --output measurements/desktop
```

Use a new output directory. [The suite catalog](suites.toml) defines case
names, sizes, scale, rate, fixtures and workload revision.

- **desktop-frames**: collections, hover, thumb drag, rail motion and forced repaints at 100% and 120%.
- **warframe-frames**: relic scrolling, reward loading, screen changes and kiosk updates.
- **poe2-frames**: item evaluation and overlay interaction against fixtures.

Desktop also supports three opt-in Foundry controls. `detent` sends eight
one-eighth detents on consecutive ticks, lets the 60-unit scroll settle,
then reverses every 40 ticks. `idle` republishes unchanged data with no input
and requires zero frames after warmup. This measures simulated 120 Hz host
ticks, not a sleeping process or compositor latency. The default release
matrix excludes these controls. Drag traces release and verify capture after timing.

In `foundry-reflow` the window contracts eight pixels per tick and returns to
its starting width every twelve ticks. Each frame must publish the requested
width and damage the full new extent. Storage is reused to measure application
reflow and rendering separately from page allocation and compositor timing.

With a fresh desktop snapshot, for example:

```bash
python3 tools/benchmarks/run.py record research/A --cases foundry-reflow --sizes 2560x1440 --scales 100 120 --samples 120 --output research/resize
python3 tools/benchmarks/run.py record research/A --cases detent idle --scales 100 120 --output research/input
python3 tools/benchmarks/run.py record research/A --cases foundry foundry-repaint --scales 200 --sizes 1600x950 --output research/zoom
```

Use 90 to 200 percent and a size large enough for the requested scale.
Desktop and Evaluate reject silently reduced zoom. Re-freeze both sides
after harness changes; old snapshots lack the repair and presentation fields.

For layer history changes, compare two frozen desktop releases over sustained
rail motion. Short runs mainly exercise an index that is still filling.
Compare early and late frame times alongside retained bytes and repair area.

```bash
python3 tools/benchmarks/run.py pair research/A research/B --control --repeats 12 --samples 1050 --scales 120 --cases rails --output research/rail-history
```

## Daemon residency

With a release build, Python protobuf and a local public recipe export:

```sh
python3 tools/benchmarks/service.py _build/cxx/release/bin/retinue-daemon \
  /path/to/ExportRecipes_en.json --samples 32 --residency \
  --protoc _build/cxx/release/vcpkg_installed/x64-linux/tools/protobuf/protoc
```

The optional workload adds 4,096 synthetic stacks and four verified partitions.
It compares an ID sort with first and repeated name sorts, then samples the
direct server 1, 7 and 65 seconds after disconnect. This separates worker
retirement from catalog expiry. The socket-activated service can exit sooner.
Compare matching workload and recipe hashes. Use the generation's RSS for
its resident footprint and sum both PSS values for shared-page accounting.
The high-water marks are per process, not simultaneous peaks.

## Isolate a pipeline cost

From the project root, run the separate [Google Benchmark](https://github.com/google/benchmark)
[experiments](../../test/support/pipeline.cpp) in a release build:

```bash
./scripts/build-clients release bench-pipeline
_build/cxx/release/test/bench-pipeline --benchmark_repetitions=9 --benchmark_enable_random_interleaving --benchmark_out_format=json --benchmark_out=research/pipeline.json
```

The grid varies the scroll step at constant viewport size: 0 rows changes
only the fractional position, 1 brings in one row, and 24 replaces the
visible set. Compare solid cells, text, and text with a background and an
overlay that depend on its measured size. Each includes a
mounted update, layout and executor round trip, but no painting. Check
`bodies/frame` before attributing a difference to incoming rows.

The `phases` probe places one isolated source at 1, 32 or 256 distinct
subpixel positions before timing. It then repairs the same position every
frame. This separates the cost of consulting and carrying accepted layer
history from drawing new variants. Check `retained_bytes` across builds.

The `artwork` cases replay the same eight vector icons once in a toolbar
or across 16 rows. Both parse the sources before timing. The cold case
clears retained samples before each repair; the warm case keeps them.
Compare the same row count. These timings do not measure file loading,
downloaded thumbnails or an entire application frame.

The inset pair repaints the same twelve rounded cards at fractional origins
on a 960×640 backing. Only the inner shadow changes. Compare `background`
and `shadow` within a build to isolate the extra work, then compare `shadow`
across builds. Neither number predicts how many cards a real frame repairs.

The layer cases repair a 128×128 target with the same 96 fills or outlines
on every frame. Cold means cleared layer history, not a new process or a
cold JIT. Warm keeps the policy's decision; check `retained_bytes` rather
than assuming it chose to cache. The executable checks the retained output
against direct replay before timing. Each probe uses two executor participants.
Time is elapsed time, CPU covers the process including its workers. Confirm
any improvement with paired application replays.

## Compare two versions

Freeze the baseline before changing the checkout. Then freeze the candidate.
Both snapshots include the selected executable and its resources.

```bash
python3 tools/benchmarks/run.py snapshot baseline --suite desktop-frames
python3 tools/benchmarks/run.py snapshot candidate --suite desktop-frames
python3 tools/benchmarks/run.py pair baseline candidate --control --output comparison
python3 tools/benchmarks/compare.py comparison/before/report.json comparison/after/report.json \
  --control comparison/control/report.json --policy tools/benchmarks/policy.example.toml
```

The control repeats the baseline in the same experiment. Review tolerances
in [the example policy](policy.example.toml) before interpreting the verdict.
If the control moves by the same amount as the candidate, rerun under quieter
conditions. Interleaving helps distribute drift but cannot remove changes
in power policy, temperature or scheduler contention.

## Reading the result

The [frame harness](../../test/support/frames.cpp) separates input, state update,
submission, completion wait and acceptance. None of those intervals alone
isolates Blend2D. Compare the cold first frame separately. Include memory,
repaired pixels and CPU when a variant changes retention.

`first_frame_ms` covers the first update through acceptance, not resource
loading or the 24 warmup ticks. Each measured sample has a `presented` flag.
`tick_samples` and `tick_*_ms` include no-frame ticks; `frame_samples` and
`frame_*_ms` count only accepted frames. Idle has no frame percentiles.
The example desktop policy compares tick p95, identical to frame p95 for
the default cases. CPU per tick includes between-tick checks; CPU per frame
is reported only for workloads requiring a frame on every tick.
Each run also records a fingerprint of which ticks presented and which
leading item the trace reported. The comparison rejects mismatched progress,
even with equal frame counts. This does not check pixel equality.

`damage_pixels` is the change since the last accepted scene. `repair_pixels`
is the backing area required by the renderer, derived from the union of
accepted damage since the rotating slot was last used (`repair_source`:
`accepted-damage-union`). Fresh or remapped buffers require full repair.
No-frame ticks rotate nothing and contribute zero to both per-tick means
(`mean_damage_pixels`, `mean_repair_pixels`). Neither measure counts overdraw.

A run's p50 is its median frame duration. Its p95 describes the slower frames:
about 95% finish at or below it. A history candle closes at the median of that
run-level metric across the session. Its body starts at the previous measured
session and its wick includes the opening value and the current run range.
The middle half of runs is spread, not a confidence interval. Colors indicate
direction, not benefit. A lower frame time is faster.

## Release history

```bash
python3 tools/benchmarks/release.py --local research/measurements/trial
```

This runs the three suites in rotating order over eight rounds without
writing history. Omit `--local` to publish a clean tagged release. For an
explicit milestone between releases, use `--checkpoint` instead. It archives
the exact clean commit without assigning it a release version. Both modes
build in isolation and recheck source identity before archiving. Use a new
output directory outside the checkout or under the ignored `research/`
directory so the measurements themselves don't dirty the source. Commit only
the generated records and any deliberate baseline selections, not raw trials.

The C++ series measure scripted input through frame acceptance. Legacy Rust
results remain browsable under their original suite names. A matching metric
name or window size does not make those measurements comparable. To compare
implementations, replay the same inputs and fixtures on the same machine,
time the same boundaries, and verify equivalent visible progress. Do not
compute a percentage between incompatible histories.
