# MCP server

Point the MCP host at the installed `retinue` executable with the single
argument `mcp`. Use a full executable path if your desktop does not inherit
your terminal's PATH. The host starts a standard-input/output process, not an
HTTP listener. [Install the service](installation.md) for requests that need data.

## Access

The default server exposes `daemon_status`, `query` and `forma_plan`.
It omits personal datasets from discovery and rejects requests for them.
For example, these are arguments to the query tool:

```json
{"dataset":"relics","filter":"era:Lith","fields":["name","grade"],"limit":10}
```

- `retinue mcp --warframe-player` exposes personal Warframe tables, including
  inventory, without granting access to the PoE2 session.
- `retinue mcp --player` grants both personal Warframe access and
  `poe2_session`. Call the latter with no arguments to read one observation and
  its recent changes. After disconnect, `historical: true` identifies the
  last saved observation, not a live character or session.
- `retinue mcp --exports-dir ./official --knowledge-dir ./community`
  binds [local catalogs](query.md#local-catalogs) for the session. Either
  directory can be supplied alone. Query arguments cannot change the paths.
  Refreshes still target the managed sources, not these files.
- `retinue mcp --world-file ./world.json --trader-file ./stock.json`
  binds [saved snapshots](data-sources.md#world-and-trader-files) for compatible
  queries. Either file can be supplied alone. Add `--file-ttl 300` to mark
  data older than five minutes as stale. The minimum is 60 seconds. Unlike a
  terminal refresh, MCP never writes these files, even with `--refresh`.
- `retinue mcp --refresh` adds `update_knowledge`. Each call checks one
  [public source](data-sources.md#manual-updates) from its advertised list.
  The terminal's `all` group is not a single source. The tool cannot select
  a URL or a local path.
- `forma_plan` takes a [loadout object](forma-plan.md) in the `loadout` field, not a path on your machine.

## Continue a query

Each dataset returns up to 100 rows by default, or up to 500 with `limit`.
If a page contains `next_cursor`, pass that string back as the **only**
argument to `query`. In a grouped result each dataset has its own cursor.
For example:

```json
{"cursor":"123456789"}
```

The cursor keeps the original selection, order, source revision and time
reference. The server remembers the last 128 cursors for this session. If
the source changed or the cursor expired, restart the original query.
A zero limit returns the count without a cursor.

Clients using the June or November 2025 protocol receive tool results in
`structuredContent` and as JSON text. March 2025 clients receive the text.
Check `isError` before using a result and check each dataset for errors
in a grouped search.

## Resources

| URI | Contents |
| --- | --- |
| `retinue://warframe/datasets` | Tables visible to this connection |
| `retinue://warframe/schema/relics` | One schema; replace relics with the table name |
| `retinue://query-language` | Filter syntax |
| `retinue://daemon/status` | Same read-only [service counters](cli.md#troubleshooting) as `daemon_status`: uptime, work and HTTP queues, attached games and resident Market cache health |

See the [query guide](query.md) for expressions. The same fields and type
checks apply to terminal and tool requests.
