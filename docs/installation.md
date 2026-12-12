# Installation

## Homebrew

```bash
brew tap zeewanderer/sundries
brew install zeewanderer/sundries/retinue
```

The overlays currently require KDE Plasma on Wayland. Warframe also needs KScreen
and Tesseract 5 with English language data. CLI and research tools do not require
a running game or desktop session unless their command uses one.

Upgrading from `wfcli`? [Migrate storage](data-sources.md#migrate-wfcli-storage)
to retain settings and saved builds. For source builds, follow
[development workflows](developer/workflows.md#build).

## Steam

In the game's **Properties > General > Launch Options**, enter the line for
your game.

**Warframe**

```text
wfcompanion launch -- %command%
```

**Path of Exile 2**

```text
poe2companion launch -- %command%
```

Keep existing wrappers such as `gamemoderun` after `--`. If Steam can't find the
command, replace its name with the output of `command -v wfcompanion` or
`command -v poe2companion` in your terminal.

Launch the game. The companion starts the daemon if needed. See the
[Warframe controls](companion.md#interaction) or [PoE2 Evaluate](poe2.md#evaluate).

## Desktop App

```bash
wfcli gui install
wfgui
```

This registers the Warframe GUI in the application menu and installs its
notification identity. See the [GUI guide](gui.md).

## Optional Service

Clients normally start the daemon when needed. Enable login autostart for
persistent watches or notifications without an open client:

```bash
retinue daemon autostart enable
retinue daemon autostart status
```

Homebrew installations use `brew services`; source builds use a systemd user unit.
See [daemon control](daemon.md) for lifecycle and idle behavior.

## Check The Setup

```bash
wfcli doctor
poe2cli doctor
```

Run the check for your game while it's open. `retinue doctor` checks all games.
These commands inspect existing state without starting the daemon. If a companion
can't start it from Steam, run `retinue daemon ensure` in a terminal and retry.
A check can remain untested until you use the corresponding feature.
See [CLI usage](cli.md), [diagnostics](daemon.md) and [MCP setup](mcp.md).
