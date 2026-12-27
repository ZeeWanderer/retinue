"""Drive the actual overlay host in a private KWin, Xvfb and session bus."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(client):
    with tempfile.TemporaryDirectory() as root:
        # A distro-wide kwinrc can start an input method that outlives the test client.
        env = dict(os.environ, HOME=root, XDG_RUNTIME_DIR=root, XDG_DATA_HOME=root + "/data",
                   XDG_CONFIG_DIRS=root + "/system-config",
                   XDG_CONFIG_HOME=root + "/config", XDG_CACHE_HOME=root + "/cache",
                   XDG_STATE_HOME=root + "/state")
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "SESSION_MANAGER",
                    "XDG_ACTIVATION_TOKEN", "KDE_FULL_SESSION", "QT_QPA_PLATFORM"):
            env.pop(key, None)
        subprocess.run(["timeout", "24s", "dbus-run-session", "--", sys.executable, "-B",
                        __file__, "--session", str(Path(client).resolve())], env=env, check=True)


def session(client):
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib

    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    name = dbus.service.BusName("org.freedesktop.portal.Desktop", bus, do_not_queue=True)
    shortcut = "org.freedesktop.portal.GlobalShortcuts"
    desktop = "/org/freedesktop/portal/desktop"
    handle = desktop + "/session/test"
    app = "io.github.zeewanderer.wfcompanion"

    class Request(dbus.service.Object):
        @dbus.service.signal("org.freedesktop.portal.Request", signature="ua{sv}")
        def Response(self, code, values):
            pass

    class Portal(dbus.service.Object):
        registered = bound = False

        @dbus.service.method("org.freedesktop.host.portal.Registry", in_signature="sa{sv}", out_signature="")
        def Register(self, ident, options):
            assert ident == app
            entry = Path(os.environ["XDG_DATA_HOME"]) / "applications" / (app + ".desktop")
            assert f'Exec="{client}"' in entry.read_text()
            self.registered = True

        @dbus.service.method(shortcut, in_signature="a{sv}", out_signature="o")
        def CreateSession(self, options):
            assert self.registered and "session_handle_token" in options
            path = desktop + "/request/create"
            self.creation = Request(name, path)
            GLib.idle_add(self.creation.Response, 0, {"session_handle": handle})
            return path

        @dbus.service.method(shortcut, in_signature="oa(sa{sv})sa{sv}", out_signature="o")
        def BindShortcuts(self, session_path, shortcuts, parent, options):
            assert session_path == handle
            assert shortcuts[0][0] == "interaction-mode"
            assert shortcuts[0][1]["preferred_trigger"] == "CTRL+Tab"
            self.bound = True
            path = desktop + "/request/bind"
            self.binding = Request(name, path)
            GLib.idle_add(self.binding.Response, 0, {"shortcuts": shortcuts})
            GLib.timeout_add(500, self.press)
            return path

        @dbus.service.signal(shortcut, signature="osta{sv}")
        def Activated(self, session_path, ident, time, options):
            pass

        @dbus.service.signal(shortcut, signature="osta{sv}")
        def Deactivated(self, session_path, ident, time, options):
            pass

        def press(self):
            self.Activated(handle, "other-action", 1, {})
            self.Activated(handle + "/other", "interaction-mode", 2, {})
            self.Deactivated(handle, "interaction-mode", 3, {})
            self.Activated(handle, "interaction-mode", 4, {})
            return False

    portal = Portal(name, desktop)
    xvfb = subprocess.Popen(["Xvfb", "-displayfd", "1", "-nolisten", "tcp", "-screen",
                             "0", "960x540x24"], stdout=subprocess.PIPE, text=True)
    try:
        number = xvfb.stdout.readline().strip()
        assert number.isdecimal()
        env = dict(os.environ, RETINUE_TEST_XVFB=":" + number)
        with subprocess.Popen(["kwin_wayland", "--virtual", "--socket", "retinue-warframe-test",
                               "--no-lockscreen", "--no-global-shortcuts", "--no-kactivities",
                               "--width", "960", "--height", "540", "--exit-with-session", f'"{client}"'],
                              env=env, stdout=subprocess.PIPE, text=True) as kwin:
            loop = GLib.MainLoop()

            def observe():
                if kwin.poll() is None:
                    return True
                loop.quit()
                return False

            GLib.timeout_add(50, observe)
            loop.run()
            output = kwin.stdout.read()
            assert portal.bound and "Warframe host verified" in output, output
            print("Warframe: portal, Ctrl+Tab, focus loss, restore, visibility and HUD verified")
    finally:
        xvfb.terminate()
        xvfb.wait(timeout=2)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--session":
        session(sys.argv[2])
    else:
        run(sys.argv[1])
