"""Offline paths, diagnostics and read-only Steam planning in an isolated HOME."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile


binary = Path(sys.argv[1])
with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
    root = Path(tmp)
    env = dict(os.environ, HOME=tmp, XDG_CONFIG_HOME=str(root / "cfg"),
               XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"),
               XDG_CACHE_HOME=str(root / "cache"), XDG_RUNTIME_DIR=str(root / "run"),
               WFCOMPANION_LOG=str(root / "logs/app.log"),
               RETINUE_SERVICE_SOCKET=str(root / "disconnected/daemon.sock"))

    def command(*args, success=True):
        result = subprocess.run([binary, *args], env=env, capture_output=True, text=True, timeout=5)
        assert (result.returncode == 0) == success, (args, result.stderr)
        return result.stdout

    def reports(*args):
        return {app["app"]: app["paths"] for app in json.loads(
            command("--json", "paths", *args))["applications"]}

    def logs(*args, success=True):
        output = command("--json", "logs", *args, success=success)
        assert "private-marker" not in output
        return json.loads(output)["logs"]

    all_apps = reports()
    assert set(all_apps) == {"retinue", "retinue-daemon", "warframe", "wfgui",
                             "wfcompanion", "poe2companion", "arccompanion"}
    assert all_apps["arccompanion"] == []
    assert all(p["status"] == "missing" for app in all_apps.values() for p in app)
    assert "cache/retinue/games/warframe/thumbnails" in command("paths", "wfgui")
    assert not list(root.iterdir())
    assert "data/retinue/daemon/state.db" in command("paths", "retinue")
    assert "disconnected/daemon.sock" in command("paths", "retinue-daemon")
    assert "cache/retinue/games/warframe/inventory.pb" in command("paths", "warframe")
    assert str(root / "logs") in command("paths", "wfcompanion")
    command("paths", "nonexistent", success=False)
    prefs = root / "cfg/retinue/games/warframe/gui.json"
    prefs.parent.mkdir(parents=True)
    prefs.symlink_to("actual.json")
    row = reports("wfgui")["wfgui"][0]
    assert row["links"] == [{"path": str(prefs), "target": str(prefs.resolve())}] and row["status"] == "missing"
    prefs.resolve().touch()
    assert reports("wfgui")["wfgui"][0]["status"] == "present"

    profile = root / ".local/share/Steam/userdata/42/config/localconfig.vdf"
    profile.parent.mkdir(parents=True)
    document = '''"UserLocalConfigStore" { "Software" { "Valve" { "Steam" { "apps" {
      "230410" { "LaunchOptions" "private-text %command%" }
      "2694490" { "other" "field" }
    } } } } }'''
    profile.write_text(document)
    for game in ("warframe", "poe2"):
        output = command("--json", game, "steam", "install", "--dry-run", "--account", "42")
        assert "private-text" not in output
        result = json.loads(output)
        assert result["preview"] and result["config"] == str(profile)
        command(game, "steam", "install", "--dry-run", "--account", "43", success=False)
        command(game, "steam", "restore", "--dry-run", success=False)
        assert profile.read_text() == document
        assert not (root / "cfg/retinue/games" / game / "companion-steam.term").exists()

    (root / "cfg").rename(root / "shared")
    (root / "cfg").symlink_to("shared")
    row = reports("wfgui")["wfgui"][0]
    assert row["type"] == "file" and len(row["links"]) == 2
    assert row["links"][0]["target"] == str(root / "shared")
    assert row["links"][1]["target"] == str(prefs.resolve())
    prefs.unlink()
    prefs.symlink_to("gui.json")
    assert reports("wfgui")["wfgui"][0]["status"] == "too many links"

    # The launch-only game has no service attachment or overlay controls.
    arc = json.loads(command("--json", "arc", "status"))
    assert arc["game"] == "arc" and arc["steam_app_id"] == 1808500
    assert arc["observation"] == "not_implemented"
    assert "launch only" in command("arc", "status")
    command("arc", "overlay", "show", success=False)

    # A missing manager isn't evidence of a healthy idle socket. In particular
    # don't connect to the activation listener to try to disambiguate.
    del env["RETINUE_SERVICE_SOCKET"]
    env["DBUS_SESSION_BUS_ADDRESS"] = f"unix:path={root}/no-bus"
    runtime = root / "run/retinue"
    runtime.mkdir(parents=True, mode=0o700)
    with socket.socket(socket.AF_UNIX) as listener:
        listener.bind(str(runtime / "service-v1.sock"))
        listener.listen()
        report = json.loads(command("--json", "service", "status", success=False))
        assert report["state"] == "unknown"
        missing = logs("all")
        assert [row["application"] for row in missing] == ["daemon", "companion"]
        assert all(row["missing"] and row["entries"] == [] for row in missing)
        assert not (root / "state").exists() and not (root / "logs").exists()
        listener.setblocking(False)
        try:
            listener.accept()
        except BlockingIOError:
            pass
        else:
            raise AssertionError("offline command activated service")

    daemon = root / "state/retinue/daemon.log"
    companion = Path(env["WFCOMPANION_LOG"])
    for path in (daemon, companion):
        path.parent.mkdir(parents=True, mode=0o700)
        path.touch(mode=0o600)
    empty, = logs("daemon")
    assert not empty["missing"] and empty["bytes"] == 0 and empty["entries"] == []

    daemon.write_bytes(b"x" * (1 << 20) + b"\nold\n1970-01-01T00:00:01Z warning: retry\r\nlast\n\npending")
    companion.write_text('old\n  {"token":"private-marker",\n'
                         '{"event":"loaded","message":"ready","extra":{"pid":42,"token":"private-marker"}}\n')
    service, client = logs("all", "--lines", "2")
    assert service["retention"] == dict(rotation_bytes=1 << 20, archives=2)
    assert client["retention"] == dict(rotation_bytes=1 << 20, archives=1)
    assert service["path"] == str(daemon) and service["truncated"] and service["bytes"] == daemon.stat().st_size
    assert service["entries"] == [
        dict(timestamp_ms=1000, level="warning", event="daemon.log", message="retry"), dict(message="last")]
    assert client["path"] == str(companion) and not client["truncated"]
    assert client["entries"][0]["event"] == "log.unreadable"
    assert client["entries"][1] == dict(event="loaded", message="ready", extra=dict(pid=42))
    assert len(logs("daemon")[0]["entries"]) == 3  # clipped first line and unfinished last line excluded
    text = command("logs", "companion")
    assert "loaded: ready" in text and "private-marker" not in text

    custom = root / "custom.log"
    custom.touch(mode=0o600)
    custom.write_text("older\n" * 49 + "token=private-marker\nchosen\n")
    chosen, = logs("daemon", "--file", str(custom))
    assert chosen["path"] == str(custom) and len(chosen["entries"]) == 50
    assert chosen["entries"][-1] == dict(message="chosen")
    for args in [(), ("other",), ("all", "--file", str(custom)), ("daemon", "--lines", "0"),
                 ("daemon", "--lines", "1001"), ("--socket", str(root / "other.sock"), "daemon")]:
        command("logs", *args, success=False)

    companion.unlink()
    companion.symlink_to(custom)
    good, bad = logs("all", success=False)
    assert good["entries"][-1]["message"] == "last"
    assert bad["error"] and "entries" not in bad and "missing" not in bad
    assert logs("daemon", "--lines", "1")[0]["entries"] == [dict(message="last")]
    assert logs("companion", "--file", str(companion), success=False)[0]["error"]
    del env["WFCOMPANION_LOG"]
    default, = logs("companion")
    assert default["missing"] and default["path"] == str(daemon.parent / "games/warframe/companion.log")
