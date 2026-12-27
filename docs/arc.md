# ARC Raiders

`arccompanion` is a launch scaffold. Gameplay observation and overlays are not implemented.
It does not connect to the daemon or create persistent data. Both commands
below report the same local installation and observation status.

```bash
retinue arc status
arccompanion status
```

In Steam, set **Properties > General > Launch Options** to:

```text
arccompanion launch -- %command%
```

`arccompanion` starts Steam's command, forwards signals and returns its exit
status. Replacing the companion can reload it without restarting the game.
