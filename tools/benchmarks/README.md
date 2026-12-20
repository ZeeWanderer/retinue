# Benchmarks

`make bench` runs every maintained headless regression suite serially, with
reports under `research/retinue/benchmarks/<UTC time>/<suite>/measurements/`.
Use `make bench BENCH_SUITE=poe2-overlay` for one suite. `make bench-list`
also lists experiments and checks that need separate setup.

For comparison with release history, use `make bench-checkpoint`. It runs the
same selected workloads, thread counts and repetitions as `make bench-release`,
but needs no tag and writes no history records. Both prepare all executables
before timing and rotate suite order between rounds. Runs are separate
processes on one host, not independent samples of different boot sessions.

Native implementations remain with their owners; this directory supplies the
catalog, process runner and report comparison. Python 3.11+ is required.

## CPU Frame Program

[Renderer compatibility](../../docs/developer/render-pipeline.md#renderer-compatibility)
defines what these comparisons establish. Shipping screenshots are diagnostic
references, not pixel goldens for a replacement architecture.

`make test-frame-lab` exercises authored screens at 100% and 120%. It checks
authored input targets and compares repaired frames with a fresh draw. It also covers abandoned
frames, backing-buffer reuse and native worker output.

For whole-page full repairs, use `bench-frame-lab-settings`,
`bench-frame-lab-foundry` or `bench-frame-lab-evaluate` with the same
`BENCH_OUTPUT`. Each writes a named JSON report with raw samples from 100% and
120% scale. Four participants render an identical input trace. Preparation
and input-to-completed-pixels are nested timings, not additive costs.
Settings covers exposure, hover and width reflow. Foundry includes scroll,
row admission, reorder, asset arrival and filtering. Evaluate alternates direct replay and optional raster reuse in both orders, with a fresh process per
block. Its CPU time covers the trace, peak RSS covers the process, and PSS is
sampled after dismissal. Each block runs the test binary from the current
checkout. Rotating-target runs check that all three buffers start with a
full repaint and later receive partial repairs. None of these timings
measure idle, damage-only presentation or scanout latency.

For an additive wall-time breakdown, prepare the `poe2-replacement` suite and
run its saved binary with `evaluate_exposure_phases --ignored --test-threads=1`.
Set `FRAME_LAB_REPORT` to a fresh JSON path and `FRAME_EXPOSURE` to `changes`
(three rotating buffers), `full` (full exposure), `native-full` (same exposure
and commands, Blend2D-owned destination workers). Each row records repair
area and seven consecutive intervals from scene resolution to acceptance.
Build separately with `BENCH_FEATURES=issue-census` for command counts; do
not compare its timings with the ordinary build.

`make bench-frame-lab-settings-target BENCH_OUTPUT=/path/to/run` writes
`settings-target.json`. It compares full replay and per-backing repair on one or three reusable
buffers. A control issues the repaired scene with Blend2D's own workers
(`native-control`). Hover, scroll, modal changes and resize are separate traces. The
report includes repaired pixels, time through preparation, and time from
input to headless acceptance after native completion. The latter includes
preparation; neither duration measures scanout.

Use `bench-frame-lab-foundry-source` or `bench-frame-lab-evaluate-source`
with `BENCH_OUTPUT` to compare full replay with source-aware repair on one reusable backing.
Both paths run the same input trace. The
reports include repair area as well as time from input to completed pixels;
a smaller repair does not by itself mean a faster frame. Foundry rotates 18
blocks per path and scale. Evaluate uses two order-balanced blocks per path
and scale in separate processes, including trace CPU time, process peak RSS
and PSS after dismissal. Both are headless, not measurements of compositor
latency.

`make frame-lab-attribution BENCH_OUTPUT=/path/to/run` runs untimed controls.
Evaluate records which source sections contributed to each edit, including
origin, opacity and coverage. Foundry counts exact pixel matches after
translation of the previous stock viewport. A match is an upper bound on
reuse, not evidence that a later frame can safely copy those pixels.

`make bench-frame-lab-output BENCH_OUTPUT=/path/to/run` rotates three actual
CPU backings: each comparison has the same age pattern. Foundry rotates repaint, transfer, and a whole-card transfer control
across scroll, hover, row admission and resize. A separate asset trace varies
zero, one and eight visible consumers of the same image. It compares local ink
and whole-card damage, each with and without transfer, on arrival, subsequent
exposure and eviction. Image decoding is outside that trace. The idle sample acquires a backing:
it measures exposure, not the cost of an idle application. Compare copied and translated
pixels with the area requiring new output. Repair area is not the number of shaded pixels: translucent layers can cover
the same pixel repeatedly. Transfers seed the target before native repair.
Evaluate compares per-backing repair with taking unchanged pixels from a distinct accepted backing. Its
process CPU and memory figures cover the whole trace.
For Evaluate, `repair_pixels` is the target's requested repair;
`cleared_pixels` is the candidate's requested destination clear after clipping. It excludes offscreen group rasterization.

`make bench-frame-lab-issue-width BENCH_OUTPUT=/path/to/run` uses the same
Evaluate input and three rotating backings with no accepted-source copies.
The pool always has four participants. Only the number admitted for the
native issue job changes (one, two or four, including its caller). Compare
motion latency and whole-trace CPU; peak memory includes the unchanged pool.

`bench-frame-lab-issue-owner` holds that admission at four and replays the
same candidate commands, isolation choices and repairs with either Retinue or
Blend2D executing the native lanes. The Blend2D-owned variant is a control:
its helper threads exist in addition to the pool, whose unused lanes stay idle.

`make frame-lab-issue-census BENCH_OUTPUT=/path/to/run` counts successful
Blend2D bridge calls on each of those Evaluate edits. The report separates
destination from scratch contexts and actual clear area from requested damage. Clear area is not
the number of pixels actually shaded. This separate build is for attribution,
not timing.

`make frame-lab-paint-edits BENCH_OUTPUT=/path/to/run` reports which paint
operations within a replaced Evaluate recording changed. Pairs are by painter
position, not guessed identity after a reorder. For Settings it compares
content-label glyphs and positions across modal changes and resize, and
counts leases retained across the edit. Unchanged glyphs do not by
themselves prove that composited pixels can be reused.

`make test-frame-lab-window` requires Cage with a headless wlroots backend.
It moves and clicks a virtual pointer on a private compositor, opens and cancels
the Settings dialog, and replaces an outstanding Wayland buffer mapping. Input
continues to refer to the accepted screen until the replacement is submitted.
It checks mapped pixels, host acceptance and a server roundtrip, not monitor
scanout or game FPS.

`make test-frame-desktop` checks Settings inside the normal GUI: real clicks
open and cancel the dialog, then navigation leaves Settings and returns in
a private headless Cage session. No daemon or game is required.

`make bench-frame-desktop FRAME_CONTROL=/path/to/frozen/wfgui BENCH_OUTPUT=/path/to/new-run`
writes `settings-window.json` with 12 paired blocks per scale (100%, 120%).
The driver alternates the frozen control and the ordinary release build,
using identical arguments and recording both SHA-256s. Cargo test features
apply to the driver, not the app.
First-visible and click-to-visible times end when an external Wayland client
samples the expected pixel. They include compositor cadence and sampling;
they are **not** render times. Per-process CPU is summed across 16 actions
in kernel clock ticks, and PSS is measured after those actions.

`make bench-frame-desktop-scroll` takes the same arguments. In each of six
paired blocks per scale it sends eight wheel actions over the Foundry grid.
A separate Wayland client waits for the card region to settle before sending
each action and observes its first changed pixels away from the pointer.
This measures response to individual scroll inputs, **not** continuous-scroll
throughput. Raw times and both binary hashes are in `foundry-window-scroll.json`.

`make bench-frame-desktop-burst` drives 96 wheel events at 60 Hz, reversing
every four events. Input does not wait for painting or sampling. The report
contains actual send times, observed changes in the grid, sample count, and
client CPU ticks. Observed changes are a lower bound, not a count of all
submitted frames. CPU time excludes the compositor and the sampling client.
Before and after the timed interval the driver reads the GUI's resident and
anonymous resident sizes, and its lifetime peak RSS, in KiB. The peak includes startup.
Each burst also records the GUI PID and its start/end in monotonic nanoseconds.
For external profiling use `perf record --clockid mono -e cycles:u --user-callchains`
with the workload and filter samples to that PID (all its threads) and interval.
Include sampled instruction pointers even when unwinding fails; dropping empty
stacks disproportionately hides generated raster code. Profiled timings do not
replace the uninstrumented comparison.

Run `make bench-frame-lab-desktop BENCH_OUTPUT=/path/to/new-run` to measure the current desktop renderer.

Each path runs in a fresh process, alternating order at 100% and 120%.
Foundry measures ten distinct events on three rotating buffers; compare each
event across processes. Settings records 64 warm frames per interaction per
process. Compare per-process percentiles, not a mix of different interactions.
Process CPU includes setup and warmup; live PSS includes the page and its
remaining buffers at trace end. Peak RSS includes program startup. Timings
end at headless acceptance, not compositor presentation.

`make bench-frame-lab-foundry-output` compares accepted-buffer transfer and timed
transfer in rotating order. For portrait arrival and reorder, the timed path
splits post-plan wall time at worker entry, copy, painter setup, replay, native
finish, return and acceptance. Each sample's intervals must sum to its post-plan
time, and pixel traffic must match the untimed path. Compare total latency on
the untimed path; individual phase medians need not sum to the median frame.
These clocks are test-driver code.

`make bench-frame-lab-foundry-copy` adds a matched trial that splits the same
copies across the frame's already-admitted workers, then joins before native
painting. It compares 30 fresh processes per path and scale, including
untraced controls. Check the whole event and its tail: a shorter copy need
not produce a faster frame.

`make bench-frame-lab-outlines BENCH_OUTPUT=/path/to/run`
compares direct glyphs with eagerly prepared vector outlines on the full
Settings page, not a text microbenchmark. Both outline variants pin geometry
while a label uses it. One releases unused paths immediately; the other allows
1 MiB of warm retention. Compare the first accepted frame separately from the
warm hover, scroll, modal and resize traces. Product bytes measure owned outline
storage, not total process memory.

With the same output directory, `make bench-frame-lab-sampled-text` compares the
selected-outline control with sampled glyph coverage and direct glyphs.
It samples on first visible use, on the calling lane; this measures the cost
of producing the mask as well as its benefit on later frames. Each selected
run admits one scale and fractional position, under a shared 1 MiB pixel
budget. Incompatible or denied draws use direct text. The report includes
live coverage bytes and successful builds; these exclude allocator overhead.
For the alternating modal trace, also compare open against open and close
against close using `action_p50_p95_ns`. The combined median obscures the
cost of rebuilding dialog-only text on open.

`make bench-frame-lab-deferred-text` takes the same arguments and compares
direct glyphs, first-use sampling and post-acceptance sampling.
All candidate paths have four participants in total. A background batch uses
one of those lanes; a foreground issue does not wait to reclaim it. The report
counts admitted batches, foreground issues with reduced width and time spent
dispatching after acceptance. Frame latency excludes that post-accept work;
process CPU includes it and completion of the last admitted batch.

`make frame-lab-opportunity-index BENCH_OUTPUT=/path/to/run` compares two
ways to count demand for glyphs: expand each issued run or expand each distinct
run at its sampling phase once and weight its dependencies by actual use.
Compare exact demand after each frame, every eight frames, and over the trace;
only the first two model decisions made before the whole trace is known.
The full histograms must agree for each interval. Counts include submitted glyphs without
visible ink; they are neither cache hit rates nor time saved. This offline
comparison does not allocate raster artifacts or change frame selection.

`make bench-frame-lab-products BENCH_OUTPUT=/path/to/run` tests reuse at actual
draw time. `evaluate-products.json` compares direct group painting, retaining
one group, and looking up completed groups by source and crop. All three use
the same target transfer. `evaluate-product-pressure.json` varies only the
retention limit. When the largest budget has no evictions or denied requests,
its final version and crop counts describe all distinct products in the trace.
Retained bytes exclude in-flight leases and are not process memory. Compare
frame tails and process CPU alongside hits; these headless timings end before
compositor presentation.

## Shared UI Workloads

Select by the change a user makes and by the stage being changed. There is no
single representative frame; a local improvement and a whole-host timing
answer different questions.

| Question | Workload | Timing boundary |
| --- | --- | --- |
| What does a quiet UI or a single ticking label cost? | `gui-rail-updates`: idle, one timer, visible timers | Events rail update; paint through native completion only if needed. Not an idle desktop event loop. |
| Does the desktop gain or lose when it must paint? | `gui-execution`: Foundry repaint, reflow, scroll; Relic scroll | Shell through native completion; no compositor. |
| Does membership churn disturb stationary siblings? | `scene-structure`: mounted and shifted; vary subtree size | Structural publication, not a frame. Pair with a host workload that actually edits membership. |
| Does the same small overlay change need new geometry, content, or both? | `wf-tooltip`: unchanged, translate, price update, toggle price | Kiosk scene preparation to mounted programs and displayed ink delta; no buffer, raster or game. |
| What does a retained overlay cost to repair or change? | `wf-overlay`: loading buffer cycle, static copy, relic scene change | Relic fixture to native completion; not screen-open latency. |
| What about pointer, scrolling, or resizing? | `poe2-overlay`: partial hover, listing scroll, scale change, warm repaint | Evaluate panel through native completion; not input-to-display or game FPS. |
| What about keyboard editing? | `text-editor`: selection and insert | Isolated editable field; excludes filtering, application dispatch and presentation. |

For text costs on listing row changes, run `make bench-gui GUI_BENCH_CASE=listing_phase_regression GUI_BENCH_FEATURES=layout-profiling,geometry-census GUI_BENCH_OUTPUT=listing.json`.
In `scroll_work`, the mounted child's `text_ns` splits owner-thread text layout into mutually exclusive times **within** `solve_ns`.
`build` is Parley layout construction; `initial_position` includes the first line layout and native glyph export; `reflow` is subsequent positioning.
Use `text_calls` to distinguish cold shaping from cache hits. Compare frame latency without profiling enabled.

Set `GUI_BENCH_TEXT_KEYS=1` on that command to record which cold builds repeat.
`paragraph_keys` has one array per scroll frame, including warm-up frames. Each pair
identifies shaping inputs and their first placement (effective width, alignment and
line limit). IDs are local to the trace; no label strings are exported. A repeat
is a reuse opportunity, not an observed cache hit. The synthetic listing repeats
reward names; use `GUI_BENCH_CASE=relic_scroll_benchmark GUI_BENCH_LIVE=1` with a
running daemon to check whether the same pattern holds for the current listing.
Run `python3 tools/benchmarks/paragraph_reuse.py listing.json` for counts and a
simulated placement-cache hit count. `--start` and `--stop` select a half-open
frame interval; earlier frames still prime the history. `--capacity` is in
entries, not bytes. The initial viewport predates the trace, so “first observed”
does not necessarily mean the application has never drawn that label.

To locate slow frames in the catalog drag benchmark, run:

```sh
GUI_BENCH_SCROLL_PHASES=scheduler GUI_BENCH_SCALE=2 GUI_BENCH_THREADS=4 \
  make bench-gui GUI_BENCH_CASE=relic_scroll_benchmark GUI_BENCH_LIVE=1 GUI_BENCH_OUTPUT=drag-1.json
# Repeat into separate files with the same catalog and settings.
python3 tools/benchmarks/scroll_phases.py drag-*.json
```

The report compares the slowest 5% of complete frames with the middle 5% and
with the same input positions in the other runs. It rejects mismatched listings
or scroll sequences. `issue_to_fence` includes native completion. This benchmark paints a whole page
headlessly, not the window's damage regions or compositor.
`scheduler` measures owner and process CPU time plus the owner's runnable delay;
it does not attribute worker waits. Use `clocks` to omit the scheduler reads.
Alternate with repeated uninstrumented runs (variable unset) to measure noise
and probe overhead before interpreting small timing differences.

For the same drag through the window's input, damage, and draw-packet paths,
run `RETINUE_BENCH_THREADS=4 GUI_BENCH_SCALE=2 make bench-gui GUI_BENCH_CASE=shell_catalog_drag GUI_BENCH_OUTPUT=shell-drag.json`.
This case requires a running daemon with a scrollable relic catalog. It rotates
three CPU buffers and measures through native completion, not display presentation.
Compare the catalog digest, per-frame offsets and visible item ranges before
comparing latency. Use `GUI_BENCH_CHECK_PIXELS=1` in separate verification runs
to hash the rendered page after every measured frame; this deliberately excludes
the rails, which can show changing world-state data.

For overlay output comparisons, set `RETINUE_BENCH_VERIFY_PIXELS=1` and
compare `final_pixels` for the same case, size, and toolchain. Warframe's
`suggestion-scroll` changes the visible relic suggestions; `scene-change`
changes the frame key on the same reward image.

To inspect layout work, add `GUI_BENCH_FEATURES=geometry-census` and set
`GUI_BENCH_SOLVER=counts` or `timed`. Supported cases: `shell_catalog_drag`,
`listing_phase_regression`, and `shell_execution_benchmark`. Each `solver`
sample groups child queries by algorithm kind, measurement or placement, and
number of known dimensions. Bounded available space is **not** a known size.
Queries minus misses gives cache hits; a custom algorithm name is present only
on dispatch. Worker queries are included.

In timed captures, hit and miss self times exclude nested queries on the same
thread. The leaf-adapter and custom-measure times are **parts of** miss time,
not extra stages. Leaf-adapter time is the custom layout's Taffy leaf call
excluding its measurement callback. Plain-leaf miss time also includes cache
and dependency handling. These are instrumented wall times: they include
probe overhead and may overlap across workers. Use probe-off runs for frame
latency; do not treat the sum of solver times as recoverable frame time.
Run `python3 tools/benchmarks/solver_census.py report.json` for mean exact-size
queries, misses and box work per frame. `--phase crossing`, for example, selects
the row-crossing frames in the listing fixture. “Box work” counts plain leaf and
flex/grid misses plus the leaf adapter for custom layouts, not custom placement.
Use `--placement-pairs` to group placement-time child measurements by custom
layout. A match means the same child and proposal were measured earlier in
that invocation. The miss count distinguishes recomputation from a cache
lookup. Matched time is inclusive of child work and instrumentation, not an
estimate of the frame time a cache would save.

### Isolating Incoming Row Cost

The 200% drag in `gui-relics` can expose a slowdown hidden by a faster
whole-window drag. It does not identify the cause: movement and replacement
of visible rows happen in the same frame. Use the following controls when
investigating this case; they are an experiment design, not additional
maintained suites.

| Hold constant | Vary | What it distinguishes |
| --- | --- | --- |
| Card count, geometry, labels and damage | No edit; translate only; replace identities at a fixed offset; translate and replace | Cost of movement, membership churn, or their interaction |
| Incoming row identities, bounds and motion | Fixed-size non-text leaves; measured labels with repeated strings; measured labels with unique strings of the same dimensions | Reconciliation versus text measurement, and whether reusable text actually exists |
| Label sequence and viewport | First visit; revisit at the same proposal; revisit at a different width | Compulsory work versus reusable shaping or placement |

Start with the existing `listing-geometry-census` movement and replacement
controls. Compare the **same input frames** across arms and count entering
cells, layout queries versus actual solves, paragraph builds, and geometry
publications. Time normal release builds separately from counter collection.
A faster ablation identifies work to investigate; removing text is not an
equivalent rendering strategy. Compare any candidate enabled and disabled
with identical content, pixels and hit targets. Check both reuse and no-reuse
inputs, then repeat on `shell_catalog_drag` at 100%, 120% and 200% before
choosing an optimizer rule. Scale alone is not a signal for admission.

Keep distributions per workload, scale and host. For a storage change that
enables a later consumer change, compare baseline, storage alone, consumer
alone (when possible), and both together. A baseline on an unchanged host
describes exposure, not the effect of the candidate.

The `listing-geometry-census` experiment compares the same Relic grid after
a four-pixel logical offset, a visible identity replacement at a fixed origin,
both edits together, and a natural row crossing. It counts world bounds
resolved, publication records, keyed geometry queries, and hit regions.
Requesting an ordered slice is not counted as reading every element.
Outside the census, it checks fresh-tree pixels and hit targets. The isolated
paint-frame comparison times patching a retained set of programs, not drawing
or presentation. Run `gui-execution` with `BENCH_FEATURES=geometry-census` to
collect the same owner-thread counts in each whole-shell frame. Use these
builds for counts, not normal-build timing. None of these counters are part
of a normal build.

## Maintained Workloads

```bash
make bench BENCH_SUITE=gui-rails BENCH_THREADS=4 BENCH_RUNS=7 \
  BENCH_OUTPUT=research/retinue/benchmarks/rails-candidate
make bench BENCH_SUITE=poe2-overlay BENCH_THREADS=4 BENCH_SAMPLES=120 \
  BENCH_OUTPUT=research/retinue/benchmarks/poe2-candidate
```

Also available: `wf-overlay`, `gui-foundry`, `gui-relics` and `gui-drag`.
`text-layout` compares native paragraph reflow with fresh shaping and run resolution;
it excludes painting and platform presentation.
`label-placement` isolates positioning glyph runs on a fresh label.
`scene-structure` inserts or removes one leaf and counts the unchanged geometry
and placement records republished alongside it. In `mounted-*` the untouched
sibling comes first; in `shifted-*` its preorder position changes without a move
on screen. Neither case measures scrolling or drawing.
`text-view` measures production `view::Text` updates: fresh trees, width changes, color-only
changes and line-limit elision. It includes layout and command recording, not painting.
`view-ir` is a representation experiment: the same Cycle display through retained
ViewTree or handwritten template bindings, with pixel parity checked separately.
It measures no-op, timer, color, width and offset updates, with and without native
painting, at 100/120/150%. Templates fuse static wrappers manually; this is not a
compiler or full-app speedup. Instance byte counts exclude owned/backend storage.

`view-ir-observed` keeps 32 rows mounted and changes one observable row. Unlike
collection restaging, this measures dependency-driven updates with the same
observation registrar on both backends. It covers no-op and timer changes at
100/120/150%, with separate update-only and painted cases. Its `context` case
adds retained ViewContext and clock handling, but requests no ticks. The `compiled`
case uses the new typed authoring compiler instead of handwritten IR bindings.
Native pixels and materialized bounds are checked outside timing; no application
migration or compositor work is included.

`view-ir-input` changes one observed callback payload among 32 or 512 mounted
controls. It measures owner evaluation and published input updates, not pointer
dispatch or painting. The unchanged case checks that input support adds no recurring
work. Fixture tests compare target bounds/options and preserve recorded programs.

For allocation attribution, build with `make test-ui-sdk UI_TEST='--lib --no-run'`,
then run the emitted test executable under DHAT/heaptrack with the selector
`ir::collection_benchmark::allocation_profile --exact --ignored --test-threads=1`.
This reuses the 32-item workload at 120% without timing queries or native painting.
Select `RETINUE_ALLOC_BACKEND=graph|views`, `RETINUE_ALLOC_CASE=noop|timer|reorder|replace|filter-cycle`
and `RETINUE_ALLOC_SAMPLES=400`. Compare two sample counts to separate recurring
allocations from setup; totals include startup and shutdown. Debug allocation
profiles are attribution evidence, not release timing or total application memory.
The selector `ir::observation_benchmark::allocation_profile` instead exercises
observable invalidation, with backends `graph|context|compiled|views` and cases `noop|timer`.
Use `ir::input_benchmark::allocation_profile` for published callbacks, with backends
`graph|views` and cases `noop|handler`; it uses 32 controls and no timing queries.

`text-editor` measures a single field's input and native painting at 100/120/175%:
retained repaint, selection, viewport resizing and text insertion. No presentation.
`execution` compares serial work, individual DAG jobs and four-item batches for
native shaping, card rasters and row composition. `BENCH_THREADS` bounds the CPU
pool; each offscreen native pass uses its caller only. Pixel equality is a separate
correctness test. This workload does not represent a complete application frame.
`layout-batches` compares caller-serial, queued-serial and cooperative sibling
layout for real grid/stack/Text trees. It includes cold state allocation,
partitioning and completion, with warm font registrations. The reflow case keeps
shaping caches while alternating widths; the skewed case clusters long text to
test load balancing. Compare `reflow-*` with `sparse-reflow-*` to hold the
live tree and proposals constant while scattering its slots across a 16x larger arena.
It excludes body evaluation, paint recording and presentation;
it is not a full-frame speedup.
`gui-execution` compares direct owner painting, immutable packet painting on the
owner, queued native execution with inline layout, and queued layout plus native
execution. It includes fixture layout, recording, cache preparation and native
completion at 100/120%, separating owner work from layout waits and native work.
It excludes platform presentation and remote artwork. The queued-layout case is
also checked against inline layout for exact frame pixels.

For exclusive owner-thread attribution, use the same `gui-execution` suite with
`BENCH_FEATURES=profiling`. `known_resources.owner_exclusive_ns` partitions each
frame across all UI roots; its per-phase means are retained in numerical reports.
Use `BENCH_FEATURES=ir-profiling` for the finer (more expensive) IR trace.
`known_resources.owner_ir_ns` subdivides only `ir` into observation, typed
output resolution, retained composite handling, staging, keyed children,
topology, publication (including the name index), retirement and the remaining
dispatch time. Corresponding `work_counts.ir_*` count entries, not nodes.
Detailed reports also retain means separately for frames with a topology walk
(`ir_structural_*`) and without one (`ir_stable_*`). Do not
add these to the parent again. A shared helper called from another phase
stays charged to that phase.
`body` covers application view builders; `record` covers paint callbacks (including
native text preparation); `programs` covers recorded-program compilation. `ir`,
`bindings`, `reconcile`, `projection` and `input` cover framework work. `layout`
is owner-side solving/admission/publication, not concurrent worker CPU time.
`BENCH_FEATURES=layout-profiling` adds queued-job timing. In
`known_resources.layout_job_ns`, dispatch, worker wall time and pickup are
sums over completed jobs. Only the four `layout_wait_*` columns partition
owner wait: when jobs overlap, solving takes precedence over dispatch, then
pickup. Serial CPU excludes the parallel work scope; batch CPU sums the
executing child groups, including the caller's share. Split and merge CPU
are subsets of serial CPU, not extra work. Slot-map and gather CPU are parts
of split; gather lends disjoint mutable geometry to the groups. Batch wall
measures the whole parallel scope, not the sum of worker CPU. The layout
computation count excludes solver cache hits. Use work counts to distinguish
the per-frame means from costs per job. All worker probes compile out by default.
`host` is residual application/host work, not proven pure framework overhead.
Preparation, submission and completion waits have separate fields. Native elapsed
time overlaps native wait: do not add it again to this exclusive partition.
Use uninstrumented runs for performance verdicts. Features are part of snapshot
identity, so instrumented and ordinary builds cannot form a paired comparison.

`poe2-overlay` measures settled Evaluate graphs at 100/120/150%, from panel preparation through native completion. Warm repaint, hover, partial hover, scrolling and changing scale use the same graph executor as the overlay. It does not measure compositor presentation.

The runner builds one release test binary, verifies an exact ignored-test selector,
saves it with source/binary/toolchain/fixture provenance, then runs independent
processes. It does not stage or reload applications. Each run gets fresh XDG
cache/config/state directories; OS file cache is **not** flushed. Fixture-only
GUI traces do not represent a fully populated live artwork cache.

The output contains `snapshot/`, `measurements/report.json`, per-run native JSON
and process/build logs. Direct collection defaults to seven runs; fewer are useful
smoke checks, not enough for a performance verdict. GUI traces have fixed lengths;
`BENCH_SAMPLES` controls overlay warm frames.

Raw reports live in ignored `research/`. Selected compact measurements can be
archived as [JSON records](history/records/). The [performance history](https://zeewanderer.github.io/retinue/research/benchmarks/) tracks the same test setup across code, compiler and system changes. Each session has an ID, UTC timestamps
and source provenance. A commit identifies the measured code; it need not have
its own run or become a baseline.
In the history chart, session order separates runs made seconds apart; elapsed
time shows their actual spacing. The source link identifies the measured commit,
the binary hash identifies what ran, and the data link identifies one session.
Repeated measurements of the same binary are useful controls. Candles open at the
previous session median and close at the current median; wicks include the open
and all observed run values. A missing measurement breaks the sequence. The table
retains the middle 50% of independent runs, not a confidence interval. Use **Compare against**
to see absolute and relative changes from the previous session or a specific run.
Leave **Configuration** on **All** to see end-to-end trends; narrow it to isolate recorded
conditions. Only the regression test requires an exact configuration match.
The rail scenario measures window chrome with an unpopulated Foundry, not a
populated grid reflow. Use the scrolling/drag scenarios for populated grids.
`gui-rail-updates` exercises the production compiled Events rail with 18 fissures
at 100/120/150%: idle, one countdown, all visible countdowns and warm repaint.
Inline and queued layout share the same fixture. Reports separate owner work,
layout waits, preparation and native painting, plus layout/recording counts.
Native `known_resources.work_counts` arrays become named count metrics in the
normalized history; each array must cover exactly the measured frames.
Use at most 3,000 samples so countdowns remain in their seconds-resolution range.
Fresh-layout pixel checks run outside measurement; network and remote artwork
are excluded.

For stronger A/B evidence, prepare each revision separately, then interleave the
saved executables without compiling during measurement:

```bash
make bench-prepare BENCH_SUITE=gui-rails BENCH_OUTPUT=research/bench/before
# After implementing the candidate:
make bench-prepare BENCH_SUITE=gui-rails BENCH_OUTPUT=research/bench/after
python3 tools/benchmarks/run.py pair research/bench/before research/bench/after \
  --output research/bench/paired --repeats 8 --threads 4
python3 tools/benchmarks/compare.py research/bench/paired/before/report.json \
  research/bench/paired/after/report.json --policy research/bench/policy.toml \
  --output research/bench/verdict.json
```

Each round measures both builds; alternating order gives ABBA blocks. Use the
same build environment for both preparations. `bench-prepare` shares compiler and
sccache settings with normal Make builds; invoking the Python preparer directly
requires supplying that environment yourself. All-else-equal is still the
operator's responsibility: stop unrelated builds, keep power mode stable and
record whether the machine is busy. The runner samples system load after each run
and records CPU seconds and involuntary context switches for the entire benchmark
process. The history page shows the median of the per-run switch rates. These
can include expired time slices as well as preemption. No runs are filtered out.
Copied binaries are local snapshots, not portable packages; keep their dynamic
runtime libraries installed. Native dependency revisions are recorded, not
assumed equivalent.

For a close call, add `--control` to `pair` and omit `--repeats` for 12 rounds.
Each round now runs the baseline twice and the candidate once. Every six rounds
cover all orders. Pass `--control research/bench/paired/control/report.json` to
`compare.py`. Each candidate is compared with the average of its two controls.
If the 95% interval for the mean difference between identical controls does not
fit within the tolerance in both directions, the case is inconclusive. This
checks repeatability during the experiment, not across kernels or sessions.

Check repeatability before interpreting small differences: use the same snapshot
for both arguments to `pair`. Inconclusive identical-binary comparisons indicate
that the run cannot reliably resolve the chosen tolerance. Keep that evidence;
do not enlarge tolerances simply to pass a candidate.

On Linux, `taskset --cpu-list <CPUs> python3 tools/benchmarks/run.py pair ...` can
reduce migration and SMT variability. Use `lscpu -e=CPU,CORE,SOCKET` to choose
distinct physical cores, with enough CPUs for the requested thread budget. Apply
the same mask to both builds and repeat the identical-binary check. This affects
only benchmark processes; it neither isolates those cores from desktop activity
nor recommends an application scheduling policy. Affinity is recorded and forms
part of the comparison/history identity.

Use a reviewed policy based on repeatability and a practical latency/resource
budget. [policy.example.toml](policy.example.toml) is syntax, **not an approved
baseline**. No policy or baseline is overwritten automatically. Rules may target
individual case IDs (literal match) or use a glob; exactly one rule must cover
each case. Each rule selects one primary lower-is-better metric. Other phase,
CPU and resource metrics remain available in the report; use another policy to
evaluate them. Absolute tolerances use the selected metric's unit, not always ms.

For reports from the same `pair` invocation, the comparison resamples the
within-round differences. Other reports, including historical runs without
pair identities, are resampled independently. The unit is a process run,
not a frame. This yields a reproducible two-sided 95% interval on the difference
of means and `max(absolute, baseline * relative)` as practical tolerance:

| Verdict | Meaning | Exit |
| --- | --- | --- |
| `pass` | Entire interval stays within allowed regression | 0 |
| `regression` | Entire interval exceeds tolerance | 1 |
| `invalid` | Incomplete session, incompatible metadata or missing cases/metrics | 2 |
| `inconclusive` | Too few samples or interval crosses tolerance | 3 |

These are per-case intervals, not a simultaneous confidence guarantee across all
cases. Repeat suspected failures. Seven processes is a minimum, not proof of
stable tails. Do not use the p99 of a 60-frame run as a tail-regression gate.
There is no calibrated hard timing gate yet; shared CI runs the tooling tests and
deterministic work-budget tests, not workstation timing thresholds.

Update `suites.toml` when adding a maintained workload or ignored native check.
Bump its workload version when input sequence or timing boundaries change; fixture
files are fingerprinted automatically. Normalized reports are intentionally
strict; changing their meaning requires a schema version change.

## Selected History

```bash
python3 tools/benchmarks/history.py archive research/bench/paired/after/report.json \
  --note 'Reviewed scrollbar repair change'
python3 tools/benchmarks/history.py baseline MEASUREMENT_ID \
  --reason 'Accepted after repeatability and correctness checks'
python3 tools/benchmarks/history.py compare research/bench/candidate/report.json \
  --policy research/bench/policy.toml
```

Archive meaningful changes, release checkpoints and reproduced regressions, not
every commit. Only measurements built from a clean checkout of a commit in the
repository's history can be archived. To publish a working-tree experiment,
commit the change and rerun the benchmark; do not relabel its old result.
Records are immutable; baseline selection is separate and explicit.
For an LLVM LNT instance, export a record with
`python3 tools/benchmarks/timeline.py lnt MEASUREMENT_ID > run.json` and use
`lnt submit SERVER_URL run.json`. The LNT `nts` export includes timing metrics
in seconds, one sample per process. Memory and counter metrics remain available
in the static browser. See [LNT's import format](https://llvm.org/docs/lnt/importing_data.html).
Git retains the selection reason and previous measurement. Series match workload,
fixtures, build settings and machine, not source commit. Uncommitted candidates
can still be compared locally against a compatible baseline. Raw frames, traces, binaries and
logs stay outside Git. No baseline is selected until a clean run is reviewed.

## Profiling

Use [external profilers and matching debug symbols](../../docs/developer/profiling.md)
to explain regressions. There is no embedded capture service. Profiled runs are
diagnostic evidence, not timing baselines; keep their outputs separate from the
unprofiled reports above.

## Exploratory Native Reports

The direct Make targets below retain the original detailed measurements and
experiment knobs. They are not accepted as regression reports without the
independent-run envelope above.

For the actual GUI rail animation, compare `make bench-gui
GUI_BENCH_CASE=rail_animation_benchmark
GUI_BENCH_OUTPUT=research/rails.json` against the same command with
`GUI_BENCH_BOUNDING_DAMAGE=1` and a different output path. Alternate run order;
keep unrelated builds and benchmarks stopped.

```bash
make bench-overlays
make bench-overlays BENCH_SAMPLES=120 BENCH_OUTPUT=research/retinue/benchmarks/render-after
make bench-overlays BENCH_THREADS=2 BENCH_OUTPUT=research/retinue/benchmarks/render-queued
make bench-overlays BENCH_THREADS=2 BENCH_HZ=60 BENCH_CASES=warm-repaint,scene-change
make bench-overlays BENCH_THREADS=4 BENCH_HZ=60 BENCH_CASES=hover,hover-partial
make bench-overlays BENCH_THREADS=2 BENCH_HZ=30 BENCH_CASES=static-full-repaint,scene-change,loading-buffer-cycle
python3 -m unittest discover -s tools/benchmarks
```

Default native reports: `research/retinue/benchmarks/<UTC time>/{warframe,poe2}.json`.
The target builds release test binaries, uses deterministic fixtures and needs
neither game nor daemon. It does not stage binaries or reload a running companion.
The helper is compiled only into tests; normal companions have no instrumentation.

PoE2 also reports description, scene update, preparation, submission and native
completion totals, plus changes to the retained pixel layers. Compare the same binary with
`RETINUE_BENCH_REBUILD_LAYERS=1` and/or `RETINUE_BENCH_FULL_REPLAY=1` to disable local
reductions. These counters include cold/warmup frames; warm latency samples do not.
`RETINUE_BENCH_NO_LAYERS=1` disables optional subtree promotion while retaining
command reductions. Reports include promotions, demotions and peak layer bytes.

Each case records setup, first paint, warm p50/p95/p99/max, raw frame samples,
caller and process CPU time, process RSS/high-water RSS and known pixel-buffer sizes.
Reports include CPU, kernel, Rust version and Git/dirty identity. Keep the machine
similarly idle for comparisons; run multiple times before interpreting small changes.
No unstable timing threshold is enforced in CI.

`BENCH_THREADS=1` (the benchmark default) queues work on the caller; values from
`2` through `8` include native workers. Zero is rejected. The count includes
the caller, not just workers. Reports record requested mode and
actual native thread count. Completion is inside the timed frame. Compare counts
in both execution orders; lower wall time can still consume more total CPU.
Production uses the same queued renderer, with preferred budgets of two for
Warframe and four for PoE2, capped by available CPUs. Benchmarks override the
budget to measure diminishing returns.

`BENCH_HZ=0` runs without idle gaps to measure throughput. A positive value caps
repaint cadence by sleeping between frames. `BENCH_CASES` selects exact case
names separated by commas; an empty value runs all cases.
Warframe's `loading-buffer-cycle` rotates three owned buffers through program
resolution, damage planning and native completion. `static-full-repaint`
explicitly requests a full repaint of unchanged artwork; it does not measure idle.

Latency excludes the sleep; CPU utilization includes the entire measured interval.
`process_cpu_percent` uses 100% for one logical CPU and includes all native workers.
`process_cpu_percent_available` divides that value by the process's available
logical CPU count. Neither is a measure of processor throughput capacity: SMT,
CPU frequency and shared resources matter. Reports include achieved repaint rate
and frames whose render duration exceeds the requested interval.
Compare utilization at the same cadence and workload. A continuous-throughput
run is not normal companion CPU usage; a paced headless run still excludes
observation, input, compositor and game activity. A live idle view can skip paint.

| Companion | Cases |
| --- | --- |
| Warframe | Static-frame reuse/copy; changed scene |
| PoE2 | Forced warm repaint; full/partial hover; listing scroll; alternating 5% scale |

PoE2 uses 1080p and 1440p at 100%, 125%, 150% and 200% UI zoom. Warframe uses
1080p, 1440p and 2160p; its scale field is buffer scale, not independent UI zoom.
Its fixture has embedded chrome but no
daemon-delivered artwork. Warm-repaint deliberately calls paint even though a
clean live view would skip it.
`hover` and `hover-partial` exercise the same Search hover changes, with full or
clipped painting. `repair_pixels` records the selected raster area. They use one
buffer; rotating-buffer correctness is covered by unit tests, not these timings.

RSS covers the whole test process, not just caches. High-water RSS is cumulative
across cases; known resources are partial accounting, not total retained memory.
PoE2 reports chrome cache hits, misses, evictions, cached/live bytes and
bytes retained by callers. These exclude source decoding and font geometry.
Native image counters include pixels retained by queued operations, overlap cache
totals, and exclude native metadata. Process CPU includes native workers; caller
CPU alone does not. Background image preparation is not exercised. These headless
results exclude compositor uploads, frame scheduling, game impact and network I/O.

Extend cases alongside shared cache/damage changes: decoded/raster bytes and
evictions, preparation misses, partial-versus-full damage, caret, remap and
asynchronous asset replacement. Live idle wakeups, input latency and KWin/game
frame pacing require separate captures, not extrapolation from these reports.

## Mapped Scheduling

```bash
make bench-overlay-scheduling
make bench-overlay-scheduling BENCH_SAMPLES=120 BENCH_SCALES=1,1.25,1.5
make bench-overlay-scheduling BENCH_CASES=async-hover BENCH_SCALES=1
```

Requires a Wayland session with layer-shell and presentation-time support. Shows
a temporary, click-through Evaluate fixture on the real compositor. It takes no
keyboard focus, sends no game input and makes no network requests. The game and
daemon are optional. Existing companion processes are not replaced or reloaded.

Compares the former 16 ms mapped/100 ms hidden polling policy without explicit
worker wakes against current wake/deadline scheduling, in ABBA order. Both use
identical current rendering, caches and surface code: this isolates scheduling,
not the cumulative difference from an older application build. Four rendering
threads by default; `BENCH_THREADS` overrides this for both policies.

Cases: mapped idle, asynchronous hover changes, asynchronous listing scroll and
the current 70 ms loading animation deadline. Scripted updates model worker-ready
notifications, not physical mouse/keyboard latency. Cold mapping and 600 ms of
buffer/cache warmup are retained in the trace but excluded from latency summaries.

`poe2-scheduling.json` records ready-to-paint, completed paint, commit-to-present
and ready-to-present p50/p95/p99, presentation intervals, discarded/unresolved
frames, coalesced updates, dispatch counts, CPU utilization and memory. Presentation
uses the compositor's advertised clock; timestamps from different clock domains
are never directly subtracted. Unsupported presentation timing fails explicitly.

`make bench-overlay-transfer BENCH_SCALES=1,1.2` uses the same mapped fixture
with deadline scheduling throughout. It compares full repaint, incremental repair,
current donor selection and reuse of the latest slot when released. Compare CPU
and frame timings alongside copied/repaired pixels, peak SHM and how often the
candidate actually selected a released latest slot. Allocation is not RSS.

Run with `RETINUE_VERIFY_SHM=1` separately for correctness. Before attachment,
the validator checks the complete target against full replay of that same frame's
commands. It also checks that applying the announced damage to the previous
committed image reconstructs the new one. Validation runs are not timing data.
An update belongs to the frame whose rendering was prepared with that revision,
not whichever frame happened to commit after the update arrived.
CPU totals exclude warmup and include producer and final feedback drain; 100%
means one logical CPU. Recording is bounded
in RAM and written between cases, not per frame. Normal builds exclude it.

Keep display refresh, game/background load and scale unchanged during a run.

For physical pointer input use `make bench-overlay-pointer BENCH_SECONDS=20 BENCH_SCALE=1.2`.
Move the pointer between controls on the temporary Evaluate panel. This fixture
accepts pointer input only inside the panel; it never requests keyboard focus.
The report measures handler entry to compositor presentation for changed hover
states, not hardware-to-screen latency. It counts adjacent motions within each
Wayland pointer batch (discrete events break a run) and motions received during
raster work. It records neither positions nor key events. No timed hover
changes is a missing sample, not zero latency.
No noisy performance threshold is enforced. This measures overlay scheduling and
presentation only, not game impact. Game frame-time recording remains separate.

## GUI Memory And Motion

### Memory And Motion

```bash
GUI_BENCH_CYCLES=6 make bench-gui \
  GUI_BENCH_CASE=interaction_residency_benchmark GUI_BENCH_LIVE=1 \
  GUI_BENCH_OUTPUT=research/retinue/benchmarks/gui-memory.json

```

Memory cycles exercise filters, queries, scrolling, category/page changes, context
menus, rails and scales. They use the real layout/cache paths but no desktop input
or account mutations. Compare matched end states across several cycles, not a
single open/close pair. Output is streamed so measurements do not grow the heap.
Preparation/paint timing excludes the memory diagnostic snapshot itself. It still
includes asset preparation and any required daemon reads, so use the focused
render cases to isolate allocator or raster performance.

For Valgrind, first build the test through Make, then run the resulting `wfgui`
test executable under Memcheck or Massif with the same environment and
`shell::benchmark::interaction_residency_benchmark --exact --ignored --test-threads=1`.
Store logs under `research/`. Valgrind memory overhead and timing are not application
measurements; use it to attribute allocations and find invalid accesses/leaks.

An isolated `LD_PRELOAD` allocator comparison covers Rust's system allocator and
native Blend2D/AsmJit heap allocations. A Rust-only allocator replacement does not.
Keep allocator options explicit and compare RSS, live resources and latency;
lower retained memory may cost more page faults. Never change the user's global
allocator configuration for a benchmark.
## Optional Raster Diagnostics

For the desktop execution suite, `BENCH_FEATURES=product-census` records
how many optional images were built, how many were subsequently imported at
least once, their byte totals, and the number of imports. A gap between built
and used products identifies speculative work that did not pay off during the
sample window. Compare frame timings with this feature disabled.
