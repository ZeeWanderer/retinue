"""Probe a managed but stopped daemon without waking its listener."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def session(client, root):
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib

    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    name = dbus.service.BusName("org.freedesktop.systemd1", bus, do_not_queue=True)
    interface = "org.freedesktop.DBus.Properties"
    service = "/org/freedesktop/systemd1/unit/retinue_2ddaemon_2eservice"
    listener = service.removesuffix("service") + "socket"
    executable = root / "registered prefix/bin/retinue-daemon"

    class Unit(dbus.service.Object):

        @dbus.service.method(interface, in_signature="ss", out_signature="v")
        def Get(self, kind, key):
            if key == "Listen":
                assert self.__dbus_object_path__ == listener and kind == "org.freedesktop.systemd1.Socket"
                return dbus.Array([("Stream", str(address))], signature="(ss)")
            if key == "ExecStart":
                assert self.__dbus_object_path__ == service and kind == "org.freedesktop.systemd1.Service"
                path = str(executable)
                return dbus.Array([(path, [path, "--activated", str(root)], False, 0, 0, 0, 0, 0, 0, 0)],
                                  signature="(sasbttttuii)")
            assert kind == "org.freedesktop.systemd1.Unit" and key == "ActiveState"
            return "inactive" if self.__dbus_object_path__ == service else "active"

    objects = [Unit(name, service), Unit(name, listener)]

    def check(expected, success, directory=root):
        child = subprocess.Popen([client, "--json", "service", "status"], stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, text=True, env=dict(os.environ, XDG_RUNTIME_DIR=str(directory)))
        while child.poll() is None:
            GLib.MainContext.default().iteration(False)
            time.sleep(.002)
        out, err = child.communicate()
        assert (child.returncode == 0) == success and json.loads(out)["state"] == expected, (out, err)

    runtime = root / "retinue"
    runtime.mkdir(mode=0o700)
    with socket.socket(socket.AF_UNIX) as pending:
        address = runtime / "service-v1.sock"
        pending.bind(str(address))
        pending.listen()
        executable.parent.mkdir(parents=True)
        executable.symlink_to(client)
        check("idle", True)
        # A different session can itself have a writable Unix socket at
        # the same relative name. Neither endpoint should be activated.
        other = root / "other"
        (other / "retinue").mkdir(parents=True, mode=0o700)
        check("unavailable", False, other)
        with socket.socket(socket.AF_UNIX) as unrelated:
            unrelated.bind(str(other / "retinue/service-v1.sock"))
            unrelated.listen()
            check("unavailable", False, other)
            unrelated.setblocking(False)
            try:
                unrelated.accept()
            except BlockingIOError:
                pass
            else:
                raise AssertionError("status connected to the wrong endpoint")
        executable.unlink()
        check("unavailable", False)
        executable.touch(mode=0o600)
        check("unavailable", False)
        executable.unlink()
        executable.symlink_to(client)
        address.unlink()
        check("unavailable", False)
        address.touch(mode=0o600)
        check("unavailable", False)
        pending.setblocking(False)
        try:
            pending.accept()
        except BlockingIOError:
            pass
        else:
            raise AssertionError("status connected to the idle service")
    assert objects


if __name__ == "__main__":
    if sys.argv[1] == "--session":
        session(sys.argv[2], Path(os.environ["HOME"]))
    else:
        with tempfile.TemporaryDirectory() as root:
            env = dict(os.environ, HOME=root, XDG_RUNTIME_DIR=root)
            env.pop("RETINUE_SERVICE_SOCKET", None)
            subprocess.run(["timeout", "20s", "dbus-run-session", "--", sys.executable, "-B",
                            __file__, "--session", str(Path(sys.argv[1]).resolve())], env=env, check=True)
