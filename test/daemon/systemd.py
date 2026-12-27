"""Exercise the actual user manager against a unique, transient private service."""
import json
import os
from pathlib import Path
import select
import shutil
import signal
import socket
import sqlite3
import subprocess
import tempfile
import time
import uuid

import notifications as n
from migration import COMPRESSED


def command(*args):
    return subprocess.check_output(args, timeout=20, text=True).strip()


def verify_import(root, unit):
    source = root / "DATA/retinue/games/warframe/builds.term"
    source.parent.mkdir(parents=True)
    source.write_bytes(COMPRESSED)
    filters = root / "CONFIG/retinue/games/warframe/notifications.json"
    filters.parent.mkdir(parents=True)
    filters.write_text('{"fissures":{"mode":"session","filters":[]}}')
    destination = root / "store"
    listener = root / "service-v1.sock"
    ctl = ["systemctl", "--user"]
    try:
        command("systemd-run", "--user", "--quiet", "--collect", "--unit=" + unit,
                "--setenv=RETINUE_WARFRAME_FEED=http://127.0.0.1:1", "--setenv=PATH=/nonexistent",
                *(f"--setenv=XDG_{kind}_HOME={root}/{kind}" for kind in ("DATA", "STATE", "CONFIG", "CACHE")),
                "--socket-property=ListenStream=" + str(listener), "--socket-property=SocketMode=0600",
                "--service-type=notify-reload", n.daemon, "--activated", destination)
        command(*ctl, "start", unit + ".service")
        with sqlite3.connect(f"file:{destination}/state.db?mode=ro", uri=True) as db:
            assert db.execute("SELECT id,revision FROM build_group").fetchall() == [("one", 3)]
        db.close()
        assert source.read_bytes() == COMPRESSED
        # An activated daemon reads only the old setting from XDG state. A
        # synthetic invisible session can watch it without calling the market.
        old = root / "STATE/retinue/games/warframe/market-presence.json"
        old.parent.mkdir(parents=True, exist_ok=True)
        old.write_text('{"mode":"invisible"}')
        old.chmod(0o600)
        session = destination / "market-session"
        session.write_text("example\nfixture-only")
        session.chmod(0o600)
        with socket.socket(socket.AF_UNIX) as peer:
            peer.settimeout(5)
            peer.connect(str(listener))
            peer.sendall(n.encode("attach_desktop {}"))
            assert "desktop_lease" in n.receive(peer)
            peer.sendall(n.encode('market { watch { account:"example" } }'))
            assert "previous_mode: INVISIBLE" in n.receive(peer)
        session.unlink()
        assert old.read_text() == '{"mode":"invisible"}'
        source.write_bytes(b"must not be read on restart")
        command(*ctl, "restart", unit + ".service")
        assert command(n.client, "--socket", listener, "warframe", "notifications") == "Fissure notifications: session"
        print("Managed first start imported legacy data without Erlang and reopened without reimport")
    finally:
        subprocess.run([*ctl, "stop", unit + ".socket", unit + ".service"], timeout=25, check=False)


def policy(listener, configured, override, *action):
    args = ("lifetime", *action) if action else ("status",)
    status = json.loads(command(n.client, "--socket", listener, "--json", "service", *args))
    expected = dict(unit_seconds=configured, idle_seconds=configured if override is None else override,
                    overridden=override is not None)
    assert status["lifetime"] == expected, status
    return status["epoch"]


def verify_update(root, unit):
    """Only a changed executable should interrupt clients, even under a stable package alias."""
    ctl = ["systemctl", "--user"]
    service, sock = unit + ".service", unit + ".socket"
    listener = root / "service-v1.sock"

    def prop(key):
        return command(*ctl, "show", service, "--property=" + key, "--value")

    def switch(version, trailer=b"", source=n.daemon):
        binary = root / version / "bin/retinue-daemon"
        binary.parent.mkdir(parents=True)
        if trailer is None:
            binary.write_bytes(b"not an executable")
        else:
            shutil.copyfile(source, binary)
            if trailer:
                with binary.open("ab") as file:
                    file.write(trailer)
        binary.chmod(0o700)
        link = root / "next"
        link.symlink_to(binary.parents[1])
        link.replace(root / "current")
        return binary

    def worker():
        children = Path(f"/proc/{owner}/task/{owner}/children").read_text().split()
        return int(children[0]) if len(children) == 1 else None

    def check():
        assert int(prop("MainPID")) == owner and listener.stat().st_ino == inode
        policy(listener, 0, 120)
        assert "Fissure notifications" in command(n.client, "--socket", listener, "warframe", "notifications")

    def await_status(expected, prior):
        deadline = time.monotonic() + 15
        while prop("StatusText") != expected or not worker() or (expected == "replaced" and worker() == prior):
            assert time.monotonic() < deadline, (expected, prop("StatusText"), prior, worker())
            time.sleep(.1)
        check()
        return worker()

    try:
        switch("first")
        command("systemd-run", "--user", "--quiet", "--collect", "--unit=" + unit,
                "--setenv=RETINUE_WARFRAME_FEED=http://127.0.0.1:1", "--setenv=RETINUE_IDLE_SECONDS=0",
                *(f"--setenv=XDG_{kind}_HOME={root}/{kind}" for kind in ("DATA", "STATE", "CONFIG", "CACHE")),
                "--socket-property=ListenStream=" + str(listener), "--socket-property=SocketMode=0600",
                "--service-type=notify-reload", "--property=NotifyAccess=main", "--property=KillMode=mixed",
                root / "current/bin/retinue-daemon", "--activated", root / "store")
        command(*ctl, "start", service)
        owner = int(prop("MainPID"))
        inode = listener.stat().st_ino
        first = worker()
        assert first
        policy(listener, 0, 120, "idle", "120")
        switch("identical")
        time.sleep(6)
        check()
        assert worker() == first
        switch("invalid", None)
        assert await_status("rejected", first) == first
        new = switch("second", b"test image")
        second = await_status("replaced", first)
        assert Path(f"/proc/{second}/exe").samefile(new)
        # The original supervisor still runs the first build.
        restored = switch("restored")
        third = await_status("replaced", second)
        assert Path(f"/proc/{third}/exe").samefile(restored)
        # Reject a candidate after pause: the resumed worker needs both
        # the old writer revision and the override, even on a resident unit.
        prior_epoch = policy(listener, 0, 120)
        switch("wrong-mark", source=Path(__file__).with_name("replacement.py"))
        command(*ctl, "reload", service)
        assert prop("StatusText") == "resumed" and worker() == third
        assert policy(listener, 0, 120) != prior_epoch
    finally:
        subprocess.run([*ctl, "stop", sock, service], timeout=25, check=False)


def verify_lifetime(root, unit, seconds):
    ctl = ["systemctl", "--user"]
    service, sock = unit + ".service", unit + ".socket"
    listener = root / "service-v1.sock"

    def prop(key):
        return command(*ctl, "show", service, "--property=" + key, "--value")

    try:
        command("systemd-run", "--user", "--quiet", "--collect", "--unit=" + unit,
                "--setenv=RETINUE_WARFRAME_FEED=http://127.0.0.1:1", f"--setenv=RETINUE_IDLE_SECONDS={seconds}",
                *(f"--setenv=XDG_{kind}_HOME={root}/{kind}" for kind in ("DATA", "STATE", "CONFIG", "CACHE")),
                "--socket-property=ListenStream=" + str(listener), "--socket-property=SocketMode=0600",
                "--service-type=notify-reload", "--property=NotifyAccess=main", "--property=KillMode=mixed",
                n.daemon, "--activated", root / "store")
        if seconds == 0:
            # No queued client and no persistent notifications: the default
            # policy would retire without creating the database.
            command(*ctl, "start", service)
            owner = int(prop("MainPID"))
            assert owner > 1 and (root / "store/state.db").exists()
            command(*ctl, "reload", service)
            assert int(prop("MainPID")) == owner and prop("StatusText") == "replaced"
        assert "Fissure notifications" in command(n.client, "--socket", listener, "warframe", "notifications")
        owner = int(prop("MainPID"))
        epoch = policy(listener, seconds, None)
        assert policy(listener, seconds, 0, "resident") == epoch
        time.sleep(1.5)
        assert policy(listener, seconds, 0) == epoch
        with socket.socket(socket.AF_UNIX) as watcher:
            watcher.settimeout(5)
            watcher.connect(str(listener))
            watcher.sendall(n.encode("watch_notifications {}"))
            assert f"epoch: {epoch}\n" in n.receive(watcher)
            watcher.sendall(n.encode(f"watch_notifications {{ applied {{ epoch:{epoch} }} }}", request=2))
            assert policy(listener, seconds, 1, "idle", "1") == epoch
            assert not select.select([watcher], [], [], 1.5)[0], "lost a live subscription"
            command(n.client, "--socket", listener, "warframe", "notifications", "session")
            event = n.receive(watcher)
            assert f"epoch: {epoch}\n" in event and "revision: 1" in event, event
            assert policy(listener, seconds, None, "default") == epoch

        policy(listener, seconds, 0, "resident")
        command(*ctl, "reload", service)
        assert int(prop("MainPID")) == owner and prop("StatusText") == "replaced"
        replaced = policy(listener, seconds, 0)
        assert replaced != epoch
        assert policy(listener, seconds, 1, "idle", "1") == replaced
        deadline = time.monotonic() + 8
        while prop("ActiveState") != "inactive":
            assert time.monotonic() < deadline, "live timeout ignored"
            time.sleep(.1)
        assert command(*ctl, "is-active", sock) == "active"
        assert policy(listener, seconds, None) != replaced
        if not seconds:
            time.sleep(1.5)
            assert prop("ActiveState") == "active"
        else:
            deadline = time.monotonic() + 8
            while prop("ActiveState") != "inactive":
                assert time.monotonic() < deadline, "configured timeout ignored"
                time.sleep(.1)
        print(f"Managed worker: unit={seconds}, live subscription, pin, idle, default and replacement verified")
    finally:
        subprocess.run([*ctl, "stop", sock, service], timeout=25, check=False)


def queued_at_idle(owner, state, listener):
    children = Path(f"/proc/{owner}/task/{owner}/children").read_text().split()
    assert len(children) == 1
    handles = Path(f"/proc/{children[0]}/fd")

    def store_open():
        return any(fd.resolve() == state / "state.db" for fd in handles.iterdir())

    # Hold only this trial's supervisor. Its worker can still reach the idle
    # barrier, leaving an exact window to queue a client before unit exit.
    assert store_open()
    request = n.encode("read_notifications {}")
    status = n.encode("read_service {}")
    with socket.socket(socket.AF_UNIX) as waiting:
        waiting.settimeout(8)
        control = os.pidfd_open(owner)
        try:
            signal.pidfd_send_signal(control, signal.SIGSTOP)
            deadline = time.monotonic() + 40
            # Span multiple idle ticks on one connection, then poll on fresh
            # sockets. Neither should restart the worker's 30-second window.
            for samples in (4, 1, 1):
                with socket.socket(socket.AF_UNIX) as monitor:
                    monitor.settimeout(5)
                    monitor.connect(str(listener))
                    for sample in range(samples):
                        if sample:
                            time.sleep(5)
                        monitor.sendall(status)
                        assert "service_status" in n.receive(monitor)
            while store_open():
                if time.monotonic() >= deadline:
                    raise AssertionError("idle worker did not release the store")
                time.sleep(.1)
            waiting.connect(str(listener))
            waiting.sendall(request)
            assert not select.select([waiting], [], [], .1)[0]
        finally:
            signal.pidfd_send_signal(control, signal.SIGCONT)
            os.close(control)
        assert "revision: 2" in n.receive(waiting)


def verify(root, unit):
    # Exercise the exact name a directly launched server would otherwise clean up.
    state = root
    listener = state / "service-v1.sock"
    service = unit + ".service"
    sock = unit + ".socket"
    ctl = ["systemctl", "--user"]

    def prop(key):
        return command(*ctl, "show", service, "--property=" + key, "--value")

    def call(*args):
        return command(n.client, "--socket", listener, "warframe", "notifications", *args)

    def start_without_demand():
        command(*ctl, "start", service)
        deadline = time.monotonic() + 4
        while prop("ActiveState") != "inactive":
            assert time.monotonic() < deadline, "idle login spawned a resident worker"
            time.sleep(.05)
        assert command(*ctl, "is-active", sock) == "active"

    try:
        command("systemd-run", "--user", "--quiet", "--collect", "--unit=" + unit,
                "--setenv=RETINUE_WARFRAME_FEED=http://127.0.0.1:1",
                *(f"--setenv=XDG_{kind}_HOME={root}/{kind}" for kind in ("DATA", "STATE", "CONFIG", "CACHE")),
                "--socket-property=ListenStream=" + str(listener), "--socket-property=SocketMode=0600",
                "--socket-property=RemoveOnStop=yes", "--socket-property=FlushPending=no",
                "--service-type=notify-reload",
                "--property=NotifyAccess=main", "--property=KillMode=mixed", "--property=Restart=on-failure",
                "--property=RestartSec=250ms", "--property=TimeoutStartSec=10s", "--property=TimeoutStopSec=10s",
                "--property=StartLimitIntervalSec=30s", "--property=StartLimitBurst=4",
                n.daemon, "--activated", state)
        node = listener.stat()
        assert node.st_mode & 0o777 == 0o600
        start_without_demand()
        assert not (state / "state.db").exists(), "service started without demand"
        mutation = f"{int(time.time())}:{uuid.uuid4().hex}"
        options = ("--mutation-id", mutation, "--if-revision", "0")
        assert call("persistent", *options) == "Fissure notifications: persistent"
        assert prop("ActiveState") == "active"
        owner = prop("MainPID")
        assert int(owner) > 1
        command(*ctl, "reload", service)
        assert prop("MainPID") == owner and prop("StatusText") == "replaced"
        assert call() == "Fissure notifications: persistent"

        command(*ctl, "kill", "--kill-whom=main", "--signal=KILL", service)
        assert call("persistent", *options) == "Fissure notifications: persistent"
        assert prop("MainPID") != owner and prop("ActiveState") == "active"
        # A login target can start the service without connecting a client.
        # Only the persisted policy should retain the new generation.
        command(*ctl, "--quiet", "stop", service)
        command(*ctl, "start", service)
        background = prop("MainPID")
        assert int(background) > 1
        time.sleep(32)
        assert prop("ActiveState") == "active" and prop("MainPID") == background
        assert call("session", "--if-revision", "1") == "Fissure notifications: session"
        command(*ctl, "--quiet", "stop", service)
        start_without_demand()
        assert command(*ctl, "is-active", sock) == "active"
        assert listener.stat().st_ino == node.st_ino
        assert call() == "Fissure notifications: session"
        assert listener.stat().st_ino == node.st_ino
        owner = prop("MainPID")
        queued_at_idle(int(owner), state, listener)
        assert prop("MainPID") != owner and prop("ActiveState") == "active"
        assert listener.stat().st_ino == node.st_ino
        print("Managed service: login demand, socket activation, reload, crash recovery, receipts and idle queue verified")
    finally:
        subprocess.run([*ctl, "stop", sock, service], timeout=25, check=False)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as private:
        verify_update(Path(private), "retinue-update-" + uuid.uuid4().hex)
    for timeout in (0, 1):
        with tempfile.TemporaryDirectory(dir=os.environ["XDG_RUNTIME_DIR"]) as private:
            verify_lifetime(Path(private), "retinue-policy-" + uuid.uuid4().hex, timeout)
    with tempfile.TemporaryDirectory(dir=os.environ["XDG_RUNTIME_DIR"]) as private:
        verify_import(Path(private), "retinue-import-" + uuid.uuid4().hex)
    with tempfile.TemporaryDirectory(dir=os.environ["XDG_RUNTIME_DIR"]) as private:
        verify(Path(private), "retinue-trial-" + uuid.uuid4().hex)
