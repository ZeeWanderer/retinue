# ARC Raiders

`arccompanion` is a launch scaffold. Gameplay observation and overlays are not implemented.
It does not connect to the daemon or create persistent data.

```bash
retinue arc companion status
arccompanion status --json
```

In Steam, set **Properties > General > Launch Options** to:

```text
arccompanion launch -- %command%
```

`arccompanion` starts Steam's command, forwards signals and returns its exit
status. Replacing the companion can reload it without restarting the game.
`arccli` is the alias for `retinue arc`.
