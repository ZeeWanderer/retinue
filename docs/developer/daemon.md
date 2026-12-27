# Daemon lifecycle

One service can serve a Warframe session, a Path of Exile 2 session, desktop
windows and short-lived queries concurrently. A lease represents one producer
for a game, not a global selection. [Installation](../daemon.md) registers
the service for a single user.

## Activation and ownership

The systemd socket outlives individual workers. A supervisor handles generation
changes. A worker owns one libuv reactor for local channels, provider readiness,
deadlines and publication. Domain services are logical owners in that
generation, not a thread or queue per feature.

The reactor issues finite computation to the shared executor. Work that can
block, such as a database transaction, runs with bounded blocking capacity.
An asynchronous HTTP operation returns through its completion callback;
waiting for a remote response must not occupy a CPU lane. See
`src/daemon/runtime.cpp` and `src/daemon/http.cpp`.

## Requests and subscriptions

The [broker](../../src/daemon/server.cpp) handles status and
[worker lifetime](../daemon.md#worker-lifetime) changes on the reactor before
allocating work. Only an unattached connection can set a managed worker's
timeout. A change restarts the idle window without revoking leases or watches.
At replacement the paused worker hands its override to the supervisor with
the final revision. The candidate or a resumed worker inherits both. The
override is not stored in the database.

Each asynchronous request gets an internal ticket. Its wire ID has meaning only
on the originating connection. Completion, disconnection and deadline compete
to retire the ticket once. A stale callback must never write into a replacement
connection. Subscriptions use bounded credit; a client that falls behind can
obtain a fresh snapshot instead of retaining every intermediate update.

Explicit persistent notifications can keep work active without an open
desktop. Otherwise demand determines which live feeds and catalog partitions
are needed. Memory residency and source validity are independent.

The first reader or save validates an inventory source and removes sensitive
fields. Readers share the checked compressed document, not a parsed JSON tree.
A native update can reuse its unchanged HTTP baseline. A restored document
must pass the same checks again.

Player queries use locally available names for filtering, sorting and display.
The default order is `type,name`, so even a page that omits the name column
can need those indexes. Each source reads and processes one partition at a
time. A diagnostics continuation for a different inventory observation
returns a conflict without running a new audit.

## Confirmed writes

The writer publishes a durable revision only after commit. Losing a reply
does not cancel an admitted write. To retry an uncertain notification edit,
reuse the reported mutation ID with the same operation. A request ID is not
an idempotency key. For a remote action with an uncertain result, reconcile
with the provider before submitting a new action.

Public Warframe Market results are not user edits. The daemon serves a
validated quote immediately and saves the price summary behind any pending
catalog replacement. A full archive queue delays new provider requests, not
cached reads. Shutdown drains accepted saves. A failed save affects cache
health, not the validity of a quote already returned.

## Build identity

Install clients, helper and daemon from the same build. The envelope version
is checked before dispatch. A version match is not proof that a replacement
worker initialized successfully. Verify the generation and live response with
`retinue service status` and the game's [doctor](health.md).

The [generation controller](../../src/daemon/generation.cpp) coordinates
readiness and retirement. While a managed worker is running, the supervisor
checks the installed path for a new [image](../../src/session/executable.cppm).
A prefix swap can replace an unchanged executable. Compare against the serving
worker, not the original supervisor, before interrupting clients. Pin the
inspected image through launch and check the alias again after probing.
A rejected build needs another file change or an explicit reload to retry.
Only a prepared worker can take ownership at the write barrier. First installation instead uses an explicit
[import](../../src/daemon/storage/migration.cpp) of durable build groups and
notification settings, not a replay of caches or old sessions.
[Systemd coverage](../../test/daemon/systemd.py) exercises activation,
replacement, recovery and idle behavior.
