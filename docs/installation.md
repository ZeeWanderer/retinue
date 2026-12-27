# Installation

## Homebrew

```bash
brew tap zeewanderer/sundries
brew install zeewanderer/sundries/retinue
```

The overlays currently require KDE Plasma on Wayland. Warframe also needs KScreen
and Tesseract 5 with English language data. CLI and research tools do not require
a running game or desktop session unless their command uses one.

For this checkout, follow [Build from source](developer/workflows.md#build).
Check that `retinue --help` lists `service` and your game. A package from an earlier release can have different commands.

## Install the user service

Run this from your normal login shell, outside Steam:

```bash
retinue service install
retinue service status
```

The installer registers the socket and service with your systemd user manager.
It checks existing data before switching to the installed executable. Re-run
after moving the installation. See [service setup and import](daemon.md).

## Steam

For a reversible setup, preview the profile, exit Steam completely, then
install the wrapper. Replace `warframe` with `poe2` for Path of Exile 2.

```bash
retinue warframe steam install --dry-run
retinue warframe steam install
```

If several profiles own the game, add `--account ID` to both commands, using
the numeric folder under Steam's `userdata`. Retinue inserts the companion
before `%command%`, keeping existing arguments. For custom shell commands
or quoted placeholders, use manual setup instead.

To undo the change, exit Steam and run `retinue warframe steam restore`.
If the launch command has changed since installation, Retinue leaves it
alone. The restore command also reads earlier Warframe setup receipts.

For manual setup, enter the line for your game in **Properties > General >
Launch Options**.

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

Launch the game. The first connection activates an idle service. See the
[Warframe controls](companion.md#interaction) or [PoE2 Evaluate](poe2.md#evaluate).

## Desktop App

```bash
retinue warframe gui install
wfgui
```

This registers the Warframe GUI in the application menu and installs its
notification identity. See the [GUI guide](gui.md).

## Check the setup

```bash
retinue warframe doctor
retinue poe2 doctor
```

Use the command for your game. Installed-file checks can run without a game.
A live check may remain untested until you visit a particular screen.
See [diagnostics](developer/health.md) for how to tell an old failure from a new one.
