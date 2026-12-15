# Companion Architecture

Ownership:

- `retinue_warframe::game_observer` owns Warframe process/build identity, read-only memory access,
  DBWIN classification, and typed evidence.
- `retinue_warframe::observation` owns shared sampling and evidence recording; [wfinspect](../wfinspect.md) owns
  research commands, output and recording limits.
- `wfcompanion` owns capture timing, OCR fallback, incidents, and daemon publication.
- `wfcompanion` overlay owns scenes, interaction, focus gating, layout,
  rendering, and display caches.
- The [daemon](daemon.md) owns canonical player snapshots, persistence, queries, Market
  access, asset resolution, and relic calculations.

Overlay state stays native. Canonical player state stays in the daemon.

## Native Modules

- `wfcompanion::runtime`: service ownership, launched-game monitor, game sessions, and bounded jobs.
- `runtime/inbox.rs`, `runtime/presentation.rs`: bounded local mailboxes and HUD/scene messages.
- `retinue_warframe::game_observer`: process identity, scoped memory reads, explicit movie diagnostics,
  and caller-driven UI transition tracking.
- `retinue_warframe::observation`: bounded GEP sampler, capture/replay, and private recording files,
  shared by companion and inspector. Readers do not depend on this layer.
- `wfcompanion::observer`: bridge lifecycle and observation policy.
- `observation/debug_output.rs`: shared DBWIN helper ownership and subscriber fan-out.
- `wfcompanion::inventory`: ordered HTTP decode and publication.
- `game_observer/inventory.rs`, `inventory/refresh.rs`: scoped native inventory reads.
- `inventory/observation.rs`: session identity, acquisition times and publication ordering.
- `wfcompanion::daemon`: local Protobuf client, bounded outbound queue,
  reconnect, replay, and request routing.
- `wfcompanion::capture`, `wfcompanion::relic`: KWin window capture, crop detection, OCR, and relic
  scene construction.
- `relic/lifecycle.rs`: context cancellation and bounded scene workers.
- `relic/evidence.rs`: armed evidence, capture phases and terminal reports.
- `retinue_native::work`: caller-owned cooperative deadlines, cancellation and I/O budgets.
- `crates/retinue-ui/src/focus.rs`: exact game window and process gate.
- `wfcompanion::presentation::overlay_host`: layer shell, SHM buffers, frame callbacks, input, focus,
  and damage.
- `wfcompanion::presentation::renderer`: fonts, static frame cache, dispatch, and previews.
- `wfcompanion::domain::media`: background image preparation and decoded-image budget.
- `wfcompanion::presentation::overlay_model`: top-level scene and presentation state.
- `wfcompanion::presentation::screens`, `wfcompanion::presentation::geometry`: screen dispatch, hit regions and render output.
- `retinue_ui` owns shared layout and host primitives; `retinue_render` executes drawing
  through Blend2D. Screen models and actions belong to each companion.

Observer work runs off the UI thread. New collectors publish a separate source
namespace instead of extending one untyped payload.

HTTP discovery validates the identified executable's manager, queue accessors and
response callback before sampling. Conflicting bindings fail explicitly; direct
and indirect response buffers are checked independently.

The HTTP sampler copies candidate bytes and waits 7 ms after each iteration;
JSON parsing and publication run on a separate decoder. Its FIFO
holds at most 16 samples and 16 MiB of retained allocations. Overflow evicts oldest
samples, reports gaps, and retries retained response buffers when capacity returns.
Transient responses can still be lost. Accepted-payload deduplication survives
retries so an old retained response cannot undo a newer accepted snapshot.

Collector reports include sampling work, actual intervals, decode time, queue wait
and overflow counters. They accompany existing reports rather than generating
periodic player revisions. `wfcli companion status --json` exposes the full report.
`wfcli diagnostics status` requests current counters without a player publication.
`wfcli doctor` summarizes installed files and live adapter evidence. Reporting rules are shared across
games; see [Health evidence](health.md).

Account seeds refresh once per second. The reader derives registry/profile fields
and getter addresses from native code, validates live vtables, and selects the
primary profile by its identity getter. It never calls game functions. Discovery
distinguishes the hex-string getter from the packed identifier getter; a missing
or contradictory representation does not produce a default seed. Discovery
failures remain separate from HTTP capture. Reports include account availability,
attempts and failures; incidents record failure/recovery transitions without identifiers.

Decoded publication retains the latest HTTP inventory and native scopes (32 MiB
combined accounted allocations), plus a separate account seed; metadata retains one state (8 MiB). Replaced
snapshots and rejected entries are counted; raw HTTP responses are not coalesced.
Producers never wait for consumer capacity.

Presentation retains only the player's HUD fields, not the inventory. Its inbox
reserves 32 messages/8 MiB for ordered scene transitions and controls, separate
from 64 status/asset messages/128 KiB. Status and asset updates coalesce by identity;
scene transitions and interaction toggles retain order. Each tick handles at most
32 events before returning to Wayland. Unmatched asset refreshes retain at most
128 entries/128 KiB. Overflow is reported; these are queue budgets, not RSS limits.
Game exit signals runtime shutdown directly, independently of presentation capacity.

DBWIN intake retains 256 records/1 MiB, with read-time timestamps and dropped-record counters.
Overflow discards oldest records and invalidates relic context. The inspector uses the same
bridge and reports queue loss. Relic intake keeps 64 commands/64 KiB in order; eight reserved
entries/8 KiB hold the two workers' completion messages and a coalesced gap marker. Rejection
reports an incident and invalidates context instead of leaving an unreliable scene active.

Resource stacks (`MiscItems`), blueprint stacks (`Recipes`) and foundry jobs
(`PendingRecipes`) refresh from native state once per second on a separate worker.
Registry, type, field and quantity-encoding bindings are discovered from the
executable once per reader. Named serializers must agree; ambiguous or changed
structures produce a discovery error. Inventory and metadata share registry and
resource layout discovery. Descriptor construction and independent native getters
must agree on resource fields. The profile is selected by descriptor and
holder backlink, not its registry key. A serializer call on a temporary is not
evidence for a profile field. Stack quantities must pass the check for the
identified representation. Reads are bounded and checked for concurrent mutation. A refresh
must match the full inventory's `LastInventorySync` and start after its capture.
Companion publishes `inventory_http` and `inventory_native` separately; the daemon
owns [canonical reconciliation](daemon.md#market-and-player-data). The decoder retains
baseline identity/timing and native deduplication state, not a mutable full inventory.
HTTP `InventoryChanges` deltas are never summed.

`TransitionTracker` has no timer. A future bounded registry watch feeds it at a
profiled cadence; production must not run exploratory heap scans or add periodic
sampling without frametime measurements. DBWIN events remain the immediate path.

## Layout

[api:Element]: retinue_ui::scene::Element

The shared [composition layer](ui-composition.md) owns keyed layout and paint.
Screens describe `Element` trees or use custom pixel layouts, then record normal
primitives through `PixelCanvas` (imported as `Canvas` in the screen dispatcher).
Taffy resolves layout; Blend2D executes the retained commands.
`PixelLayers` (imported as `Recording`) groups custom painting into locally anchored sections.

[api:Canvas]: retinue_ui::drawing::PixelCanvas
[api:Recording]: retinue_ui::drawing::PixelLayers
There is no separate one-shot layout engine or direct screen-rendering API.

Each screen owns:

- typed display model and presentation state;
- keyed composition and layout;
- painting and animation;
- hit targets;
- preview fixture and pixel tests.

Screens do not import sibling screens. `wfcompanion::presentation::screens` dispatches them. Runtime uses
`ScreenOutput` from the cached render and has no screen-specific geometry.

Use function-specific borrowed input structs when a call carries one semantic
operation with many fields. Return normal Rust values. Output pointers belong
only at FFI boundaries. Thin Blend2D wrappers use reusable image, rectangle,
circle, and mask value types while preserving the underlying C ABI.

## Rendering

[term:wl_shm::Format::Argb8888]: https://docs.rs/wayland-client/latest/wayland_client/protocol/wl_shm/enum.Format.html#variant.Argb8888
[term:wl_buffer.release]: https://wayland.freedesktop.org/docs/html/apa.html#protocol-spec-wl_buffer-event-release
[term:wl_surface.damage_buffer]: https://wayland.freedesktop.org/docs/html/apa.html#protocol-spec-wl_surface-request-damage_buffer

The Wayland surface uses `wl_shm::Format::Argb8888`. On little-endian Linux its
bytes are premultiplied BGRA, matching Blend2D `PRGB32`.

Static scene geometry is rasterized once into a cached frame. Animation:

1. restores its dirty rectangle from the static cache;
2. draws only dynamic primitives;
3. submits the same rectangle with `wl_surface.damage_buffer`.

New, resized, or invalidated buffers receive one full static-frame copy.
`wl_buffer.release` controls buffer reuse; frame callbacks control submission
timing; damage controls compositor repainting.

One background worker reads and decodes scene assets, sharing immutable pixels
by digest. Each prepared scene is limited to 64 MiB, each image to 16 MiB.
The prior scene can remain resident while its replacement loads. Apply only the
latest asset revision, then invalidate both the static frame and every surface
buffer's cache key. File reads and image decoding must not run on Wayland's thread.

The host submits retained work to Blend2D's queued renderer. Prepared images
and fonts stay valid through native completion. See [overlay rendering](overlay-rendering.md#blend2d-integration)
for thread budgets and resource ownership.

Use `retinue_ui::drawing::text` for label measurement and wrapping. Labels and
editors submit the same fractional glyph positions that Parley laid out; do not
round each character's advance or ask Blend2D to shape an already shaped run.

Passive mode has no pointer region. Interactive mode captures the surface;
screen hit regions route actions. Hit rectangles use buffer pixels; convert
Wayland surface-local pointer positions with the rendered frame's scale before
testing them. Layer-shell margins remain zero so a persistent pointer position
cannot fall into an uncapturable compositor gap.

Both hosts apply `retinue_ui::layer::OverlayLayerState` before remapping.
Unmapping resets every layer-shell property, including the layer itself. Restore
the complete role state, commit without a buffer, then wait for configure before
drawing. Do not duplicate partial compositor setup in individual games.

## Native Read Lifetimes

Resolve image-relative roots and field operands once for the identified game
process. Prefer evidence of *what the game does*: a typed field access, a named
diagnostic, or the branch and stride of a traversal. Multiple instruction sites
may yield the same field; contradictory operands are a failure, not a vote.
An alternative pattern must identify the same operation.

Each poll follows current object pointers and checks identity and bounds. A
cached heap location needs a cheaper way to verify its owner and lifetime;
otherwise reread the pointer. On a failed check, discard that location before
bounded rediscovery. Tests should move fields independently of code addresses,
remove one witness, introduce a convincing wrong match, and replay a real read.

## Relic Pipeline

### UI Anchors

Treat native discovery and UI interpretation as separate contracts:

- Discover native types and fields through registrations, constructors and
  accessors. Cross-check their relationships, not an executable-specific address.
- Scope UI reads to a known movie and named semantic roles. Allow intervening
  containers and reordered tags; never select by child index or private-use glyph ID.
- Require unique matches, effective visibility, consistent parentage and valid
  geometry. For kiosk prices, also match the title and ducat value to inventory.
- Cache object identities only while their parent/child relationships remain valid.
  Re-discover bounded subtrees when those identities change.
- Distinguish closed/hidden UI from unsupported or ambiguous visible structure.
  Report the latter through adapter health rather than treating it as empty state.

Verify discovery across retained executables and UI semantics across recorded
captures separately. Executables do not contain all externally loaded SWF layout.
`wfcli doctor` checks both the installed executable and the packaged controls.
For individual file checks or the underlying discovery details, run:

```sh
retinue-inspect compatibility warframe
retinue-inspect warframe adapter --exe /path/to/Warframe.x64.exe
```

In the adapter report check `scaleform.status` for relics and also `scaleform_geometry.status` for the
kiosk. An available result verifies relationships in that executable, not a live
read. For example, the text constructor must call the same base as the container,
install both tables on one object, and initialize its text fields. The registers
holding those values are not part of the contract.

For an automated UI-only gate, pipe the report to
`jq -e 'all(.scaleform, .scaleform_geometry; .status == "available")'`.

Regression cases should include relocation, wrappers, tag/glyph changes,
ambiguity, hidden retained text and incomplete reads. These tests improve update
resilience; they cannot guarantee compatibility with an unseen game update.

### Execution

The trigger owner handles close, dismissal and game-stop without waiting for
capture, OCR or daemon requests. At most two scene workers run, with one latest
pending job. Every result carries a cancellable context through UI acceptance;
workers also check cancellation between stages. Reward expiry is measured from
the original event, not completion of a delayed request.
OCR children have a ten-second deadline, bounded stdout/stderr and are killed
and reaped when their scene is cancelled. KWin method and pixel-read waits are
limited to three seconds per blocking operation.

Reward flow:

Selection, rewards and the kiosk share Scaleform bindings discovered once per
game session. The kiosk resolves geometry separately against the same executable;
missing geometry does not disable relic reads. Missing or ambiguous relic bindings
use OCR; a new session retries discovery. Captures store validated bindings for
offline replay.

1. Deduplicate reward debug events.
2. Traverse the reward movie's typed Scaleform registry immediately.
3. Retry incomplete/loading labels every 100 ms within the 650 ms window;
   use complete names immediately in returned order.
4. If extraction fails or times out, capture at the 650 ms stabilization deadline and OCR names.
5. Resolve labels and one quote batch through the daemon.
6. Resolve ducats, vault state, player state, set graph, and visible assets.
7. Render complete cards.

Memory order is provisional until verified across one-to-four-player reward screens. Incidents log
raw memory order; the overlay displays that same order, making mismatches visible during testing.

`wfcli companion capture arm relic-reward` records an image, bounded typed Scaleform
reads, executable bindings, per-movie completeness, and timing metadata for
one event. The arm expires after 30 minutes, cancellation, or game exit.
Triggered evidence runs independently of scene workers and price lookup, with at
most two owned jobs. Dismissing the scene does not cancel it. Screenshot capture
still waits for stabilization; memory and image are not an atomic snapshot.
Memory acquisition finishes and its session is revalidated before file output.
Captures use new owner-only directories and never overwrite an existing recording.
Capture-only read recording reuses the normal typed walker and preserves overlapping
first-seen bytes. Registry acquisition avoids heap scanning; unavailable bindings fall
back to the forensic graph with an explicit reason. One budget spans reads and writes. Admission
precedes worker creation; cancellation and shutdown stop further work between
operations, then join the workers. Byte reservations count attempted I/O, not
physical traffic. A reserved terminal report records incomplete output. Deadlines
are cooperative: they cannot interrupt a kernel-blocked filesystem operation.
Changing a scene must not cancel an explicit recording; cancelling capture, ending
the game session or shutting down companion must.

New blocking jobs must own their children, enforce finite work/output limits and
check cancellation within long loops. Do not detach work to hide shutdown latency.

Selection flow:

1. Detect selection open/close events.
2. Probe the bounded Scaleform registry and classify dynamic era labels.
3. If validation fails, capture and OCR the era at the 500 ms stabilization deadline.
4. Ask the daemon to rank owned relics.
5. Render immediately from cached data and refresh prices asynchronously.

Recommendations and reward context use generated Protobuf types through their
presentation boundary. Tests exercise encoded replies through the real scene
consumer, not just JSON fixtures or the codec in isolation. Health reports data
resolution separately from memory extraction: reading the screen successfully
does not prove the overlay received usable data.

`Forma Blueprint` is local because it is not tradable. Dynamic image behavior
is documented in [`assets.md`](assets.md); inventory indexing is documented in
[`player-data.md`](player-data.md).

## Local Contract

Transport is length-prefixed Protobuf over the shared owner-only
`$XDG_RUNTIME_DIR/retinue/daemon.sock` socket. Only the initial `hello` exchange is
newline-delimited JSON: envelope 2, `transport: "protobuf"`, `native: 1` in interfaces,
and mandatory `game: "warframe"`. PoE2 uses the same endpoint with `game: "poe2"`
and its separate `session` interface. The connection stays game-scoped; there is
no JSON session fallback. Exact Warframe interface
versions cover `datasets`, `player`, `game_metadata`, `worldstate`, `notifications`, `market`,
`overframe`, `relics`, `assets`, `builds`, `build_stats`, `diagnostics`, and `checks` independently.
Clients send only required interfaces and request optional features.

Requests:

- `get`, `subscribe`, `unsubscribe`
- `publish`
- `market_resolve`
- `market_quote`, `ducat_inventory` (local item identity, parent status and cached prices)
- `relic_context`
- `relic_planner`
- `relic_recommendations`
- `asset_resolve`
- build, notification, account, cache, and diagnostics operations owned by their
  corresponding interface group

Events:

- `dataset`: replacement subscription snapshot
- `command`: overlay diagnostic command
- `asset`: refreshed asset descriptor
- `companion_diagnostics`: correlated live status, watch, credit, cancellation or stop request

Companion subscribes to player data with `view: "hud"`: game phase/PID and DBWIN
active/line-count fields only. Inventory updates do not trigger that subscription.
Explicit `get` still returns the full dataset. Metadata-only subscribers use
`include_data: false`; projections happen before delivery to socket workers.

Daemon input frames are capped at 8 MiB; companion receive frames at 64 MiB.
Partial frames survive cancelled reads. Malformed JSON, oversized frames and
EOF before a newline close the connection and fail pending requests.
Writes retain their offset across input handling so a stalled peer cannot block
controls. Outbound, disconnected-event and replay stores each allow at most 64
entries and 32 MiB of accounted values; at most 64 RPCs await replies. Unsent
absolute state coalesces only for registered snapshot sources; capture outcomes and diagnostic reports
remain separate events. Overload is rejected and reported, not silently discarded.
Socket parent mode is `0700`; socket mode is `0600`. Same-user clients are trusted. Player data does not enter Erlang
distribution or terminal formatting contracts.

`companion.command`, `companion.diagnostics` and `diagnostics.report` are optional negotiated features.
Breaking framing changes the envelope; breaking domain semantics changes only
that interface version. Release applications remain lockstep and carry no legacy
wire adapters.

Runtime diagnostics reuse collector counters in the observer loop. At most four inventory
watches run for 1-1800 seconds at one-second intervals, with 16 terminal jobs retained.
The socket owner tracks at most 16 requests and requires an initial reply within five seconds.
One sample per watch awaits consumption credit; missed samples are counted, never replayed.
Completion bypasses credit. Native command and credit queues each hold 16 entries/8 KiB;
each socket has 32 reply slots, with a 32 KiB retained-value budget per reply. Closing that
socket cancels its watches. Diagnostics never enter player storage or reconnect replay.

## Lifecycle

Launch mode keeps companion tied to the Steam child and gives the inventory
collector ptrace ancestry. Standalone mode is managed by the CLI.

`wfcompanion::runtime::Core` owns observation, relic work, the daemon connection and shortcut
service. Shutdown cancels scene work, closes the shortcut session, releases DBWIN,
and joins observation, scene and evidence workers. The daemon stays available
until producers stop, then attempts a bounded publication flush and joins.
RPC waits cancel during quiescence; final publications remain accepted until
producer shutdown. An unavailable overlay disables interaction but leaves
observation running until game exit or explicit stop; restart to restore the overlay.
SIGTERM, Ctrl+C, partial startup and error exits follow the same cleanup path. The launched-game
monitor is separate: stopping it never terminates the game.

Game sessions include PID, process start time, executable identity and a local
generation. Readers share successful executable discovery. Replacing a session
invalidates its scenes and retires its collectors before accepting new events.
Check the session around native reads; a bare PID cannot identify delayed work.

Every resource-owning worker needs an owner and a join path. Close admission
before draining jobs, report terminal outcomes, and keep evidence lifetime
separate from scene cancellation. Do not detach workers or add per-reader timers.
Keep partial-write state outside `select!`: Tokio's `write` is cancellation-safe,
but `write_all` is not ([contract](https://docs.rs/tokio/latest/tokio/macro.select.html#cancellation-safety)).

The process owns one incident writer and joins it last. Its nonblocking queue
holds at most 128 bounded records, with 32 slots reserved from informational
traffic. The writer handles deduplication, rotation and disk I/O, reports overflow,
and drains accepted records on shutdown. Logging must not write files from
collector or UI threads.

Capture the executable path at startup and use `retinue_client::executable_path()` for sibling
tools. Prefix activation can move the running executable's `/proc/self/exe` path; helper
lookup must continue using the installed prefix.

Companion starts or reconnects to the daemon without passing Proton loader
variables into BEAM. The startup helper runs asynchronously with a 30-second
deadline and is killed and reaped on timeout or shutdown.
Reconnect replays latest observations for every owned
namespace. An active companion connection keeps an implicitly started daemon
alive.

Debug builds show the compact HUD during startup and hide it when Warframe starts.
Release builds start with it hidden. Explicit `hud show` and `hud hide` override
automatic visibility. Hidden mode keeps the transparent layer surface mapped
after its first scene because KWin may not present a detached and reused layer role reliably.
No idle render loop runs.

## Development

Build and test commands live in [`workflows.md`](workflows.md). The
[`wfinspect` guide](../wfinspect.md) covers live/offline queries, captures,
resource extraction, script analysis, and event subscriptions.

Release and development companions reload by default. For normal play, build
with `make prod` and follow [Steam setup](../installation.md#steam).
Use `make prod-companion` to rebuild just the companions and their helpers.

Later builds of the same flavor replace the companion in the same process once
relic screens, interaction and captures are idle. The game stays running;
inventory ordering and pending snapshots survive. A brief observation gap is
reported by `reload.exec` and `reload.resumed` in the incident log. A rejected
replacement resumes the old code; incompatible handoff changes require restarting
the launch wrapper. Set `WFCOMPANION_DEV_RELOAD=0` to disable reload.

`retinue-client` shares signal handling, child ownership, candidate validation and
same-PID replacement across companions. Each interaction holds a separate
reload guard until dismissal. Visibility alone never blocks replacement:
the PoE2 XP line, corner button and Warframe ducat tooltip take no guard.
Standalone settings and Market each hold a guard while open. Item capture and
the resulting Inspect or Evaluate panel share one guard, even across focus loss.
Wiki and Trade links retain a separate guard until the browser handoff finishes.
Warframe also waits for the relic and capture lifecycle to become idle.

[Market](../poe2.md#market) saves user inputs, not search IDs or responses.
Running a favorite starts a new request without reading the clipboard.
Evaluate favorites reparse saved item text and match modifiers by ID.
Market favorites resolve the saved base and optional unique name against the
current catalog, then apply the price limit and currency. Both use the current
league and stop if a saved selection is missing. The daemon validates queries
and shares the result cache and rate limits across both workflows.

PoE2 drains publication, retains unacknowledged and coalesced observations,
and refreshes the HUD on the first live reading after replacement.
ARC's launch stub retains only child ownership. Both profiles also
reload by default, controlled by `POE2COMPANION_DEV_RELOAD` and
`ARCCOMPANION_DEV_RELOAD` respectively.

Older release companions built without a watcher need a one-time restart.
Replacing a running executable
can invalidate KWin screenshot authorization until it restarts or reloads.

Preview commands live in the [user companion guide](../companion.md#previews).
Provider reference adapters share the [`ui-reference` tool](../../tools/ui-reference/README.md).

Upstream behavior and safety evidence:

- [`alecaframe-overlay-catalog.md`](alecaframe-overlay-catalog.md)
- [`overwolf-alecaframe-overlay-research.md`](overwolf-alecaframe-overlay-research.md)
