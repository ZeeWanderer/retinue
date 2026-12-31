# Command line

Run `retinue --help` for the top-level commands. Add `--help` at any level to
list its arguments. Use `--json` on a read for structured output.

```bash
retinue service status
retinue warframe datasets
retinue --json warframe query relics 'era:Lith AND NOT vaulted:true' --fields name,vaulted --limit 10
retinue poe2 session
```

The [query guide](query.md) explains filters, sorting, player data and watches.
See [local catalogs](query.md#local-catalogs) to query an unpacked snapshot.
Use [MCP](mcp.md) for a local tool connection or [Inspect](wfinspect.md)
when investigating game files. `retinue completion --help` lists shell options.

See [manual updates](data-sources.md#manual-updates) to refresh one catalog or a group of sources.

## Troubleshooting

Run `retinue paths` to see managed locations by application, even with the
daemon stopped. Use `retinue paths wfgui` to locate desktop preferences or
`retinue --json paths retinue-daemon` for the database, caches and service
units. Each entry traces symbolic links, including those in parent directories.
Missing files may simply mean a feature has not been used yet.
See [Steam setup](installation.md#steam) for launch options and restore.

```bash
retinue warframe doctor
retinue warframe status
retinue warframe incidents
retinue poe2 doctor
retinue poe2 status
retinue poe2 incidents
```

Use the three commands for your game. Doctor checks compatibility and health;
status shows the current session and incidents lists unresolved failures.
A successful installation check does not mean that a particular in-game screen
has been exercised. See [health reporting](developer/health.md) and
[service setup](daemon.md).

For an error that disappeared before you could run doctor, include resolved
incidents. Filter by a check name or the start of one:

```bash
retinue poe2 incidents --history --check service.trade
retinue warframe incidents --history --check service.market
retinue --json poe2 incidents --history
```

The [incident timeline](developer/health.md#incident-history) shows when
the failure started, whether the cause changed and when the check recovered.

For daemon load, use `retinue service status`. A running service reports uptime,
pending requests, compute graphs, HTTP transfers and the Warframe Market cache.
Counts are for memory, not disk. A catalog can be stale even if the last fetch
succeeded. Reading status does not trigger a fetch or renew the idle timeout.
For a managed installation, `idle` means the socket is ready, the daemon is
stopped and its registered executable is present. If the executable is missing
or no longer runnable, status reports `unavailable`. Starting, stopping
and failed units are reported separately. If the user service manager cannot be
queried, status reports `unknown` without connecting to the socket. An explicit
`--socket` or `RETINUE_SERVICE_SOCKET` selects a direct probe instead.

During startup, `retinue warframe hud show` and other HUD and overlay controls
wait up to three seconds for a companion to start listening. Only one control
can wait per game. A disconnect cancels it; Retinue never retries a sent
command against a replacement session.

### Live inventory diagnostics

With Warframe and its companion connected, take a snapshot or watch for changes:

```bash
retinue warframe collectors
retinue --json warframe collectors --watch --seconds 30
retinue warframe collectors --stop JOB_ID
```

Times and counts cover the current collector lifetime, not just the last second.
Compare polling work, queue delay and decode time to locate a slowdown.
The watch samples once per second for 60 seconds by default (1 to 1800).
JSON mode writes one object per line. A slow reader skips intervals instead of
accumulating old samples. The final line reports completion or cancellation.

Use the job ID from any watch or snapshot to stop it from a second terminal.
Up to four watches can run at once. Closing the connection cancels its watch.
The daemon keeps the last 16 outcomes in memory. A saved inventory cannot
satisfy a live collector request.

To investigate a nonzero read error count, query the last published report:

```bash
retinue warframe query captures source:collector --fields current,data.inventory_pipeline.read_errors,data.inventory_pipeline.last_read_error
```

`current` distinguishes a connected session from a report saved with an
inventory snapshot. A session without a complete inventory won't save a new
report. The last failed operation can remain visible after successful reads;
it doesn't mean that inventory collection is still failing.

## In-game controls

With the companion running, `retinue warframe hud show` displays its status plaque.
`retinue warframe hud hide` hides the plaque. Use `retinue warframe overlay hide`
or `retinue warframe overlay show` for the overlay itself. The same commands are
available under `retinue poe2`. An unavailable game is not a successful edit.
