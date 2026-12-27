# Local service

Run `retinue service install` from a terminal in the account that plays the game.
Do not run it with sudo or from a Proton launch command. The user service owns
data shared by the command line, desktop and companions. The socket remains
available even when a worker exits.

## Status

```bash
retinue service status
systemctl --user status retinue-daemon.socket retinue-daemon.service
journalctl --user -u retinue-daemon.service -n 40
```

**Daemon idle; socket ready** means the registered program is executable and
the listener matches this login's socket. Status checks both without starting
the worker. A read such as `retinue warframe circuit`
will wake the worker. Opening a catalog and following a live feed are different:
a one-time lookup need not keep the process running. One instance of each
game can connect at the same time.

If the socket isn't present, check that the installer ran in your desktop login
and the installation is still at the same path. If you moved the install, run
the installer again from its new location. The normal endpoint is
`$XDG_RUNTIME_DIR/retinue/service-v1.sock`. Use `--socket` only to address a
separate, already running test service.

## Worker lifetime

By default the worker exits after 30 seconds without demand. Open clients and
persistent alerts keep it running. Polling `retinue service status` does not.
The socket remains available to clients, including games launched through Proton.

To change the running service without disconnecting clients, choose one of:

```bash
retinue service lifetime resident   # Stay running even with no clients
retinue service lifetime idle 60    # Exit after 60 seconds without demand
retinue service lifetime default    # Use the unit setting again
```

These commands can wake a stopped worker. A successful change reports the
effective policy, also shown by `retinue service status` while running. The
override survives a worker reload, but ends when the service stops, restarts
or exits on idle. A foreground daemon has no idle policy.

For a persistent setting, run `systemctl --user edit retinue-daemon.service`
and set the interval in whole seconds. Zero keeps the worker running:

```ini
[Service]
Environment=RETINUE_IDLE_SECONDS=0
```

Apply it with `systemctl --user restart retinue-daemon.service`. Remove the
setting and restart again to restore the default. To start only on client
demand at login, leave the socket enabled and run
`systemctl --user disable retinue-daemon.service`. This also postpones
persistent alerts until a client connects. Enable the service again to
restore the login check.

## First start and upgrades

The default data directory is `${XDG_DATA_HOME:-$HOME/.local/share}/retinue/daemon`.
Before importing an earlier installation, stop the old daemon, including any
detached instance, and disable its development service. The installer uses
`pgrep` to check for a running legacy daemon. It verifies the previous data in
a trial import and checks for competing writers again before the final import.
It does not stop an unrecognized service. If the old socket remains after
shutdown, confirm the old process has stopped before removing that socket.

Once `state.db` exists, subsequent installs check that database instead of
replaying the import. Do not delete the database to refresh stale prices.
Build groups and preferences are not replaceable catalog data.

A running managed service checks its installed executable every five seconds.
It skips identical copies and probes a changed build before switching workers.
An idle service starts with the installed build on the next request.
A foreground daemon updates only on an explicit reload.

Run `retinue service install` after a package upgrade to update the unit files
and verify the change. If the active service
and socket definitions are unchanged, this asks the supervisor to load the
replacement and checks whether the new worker took over. A rejected candidate
does not count as a successful upgrade. With an enabled socket, updates
preserve a disabled login service. If a replacement at a different path fails
to start, the installer restores the previous managed units and their active
states. It does not roll back changes to your data.

An upgrade can temporarily disconnect clients. Check `retinue service status`
and the game's [doctor](cli.md#troubleshooting) after installing. An old client
and a new service should be updated together.

## Notifications

```bash
retinue warframe notifications
retinue warframe notifications session
retinue warframe notifications persistent
retinue warframe notifications off
```

These are alternatives, not a setup sequence. Session mode needs the desktop app;
persistent mode can deliver alerts with it closed. The setting also appears
on the Activity rail. `retinue warframe notifications --watch` follows changes
without making edits. For changes with uncertain results see
[confirmed writes](developer/daemon.md#confirmed-writes).
