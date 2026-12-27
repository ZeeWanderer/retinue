"""Exercise the screenshot command with an isolated KWin wire peer."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def session(client, root):
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib
    from PIL import Image

    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    service = dbus.service.BusName("org.kde.KWin", bus, do_not_queue=True)
    klass = "steam_app_230410"
    captures = []

    class Runner(dbus.service.Object):
        @dbus.service.method("org.kde.krunner1", in_signature="s", out_signature="a(sssida{sv})")
        def Match(self, query):
            assert query == klass
            return [(key, "", "", 0, 1., {}) for key in ("2_{skip}", "0_{other}", "0_{game}")]

    class Windows(dbus.service.Object):
        @dbus.service.method("org.kde.KWin", in_signature="s", out_signature="a{sv}")
        def getWindowInfo(self, window):
            assert window in ("other", "game")
            if window == "game" and case == "missing":
                return {}
            return {"resourceClass": klass if window == "game" or case == "ambiguous" else "other"}

    class Shots(dbus.service.Object):
        @dbus.service.method("org.kde.KWin.ScreenShot2", in_signature="sa{sv}h", out_signature="a{sv}")
        def CaptureWindow(self, window, options, handle):
            assert window == "game"
            captures.append(case)
            with os.fdopen(handle.take(), "wb") as out:
                out.write(bytes([25, 50, 100, 128] + [0]*4 + [0, 255, 0, 255] + [0]*4))
            return dict(type="raw", width=dbus.UInt32(1), height=dbus.UInt32(3 if case == "short" else 2),
                        stride=dbus.UInt32(1 << 30 if case == "oversized" else 8),
                        format=dbus.UInt32(17 if case == "rgba" else 6))

    peers = [Runner(service, "/WindowsRunner"), Windows(service, "/KWin"), Shots(service, "/org/kde/KWin/ScreenShot2")]
    for case in ("argb", "rgba", "short", "oversized", "missing", "ambiguous"):
        target = root / (case + ".png")
        loop = GLib.MainLoop()
        with subprocess.Popen([client, "screenshot", target], stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            def check():
                if p.poll() is None:
                    return True
                loop.quit()
                return False

            GLib.timeout_add(10, check)
            loop.run()
            out, err = p.communicate()
        if case not in ("argb", "rgba"):
            assert p.returncode == 1 and not target.exists(), (case, p.returncode, err)
            continue
        assert not p.returncode and b"(1x2)" in out, (out, err)
        with Image.open(target) as image:
            rgba = image.convert("RGBA")
            assert rgba.size == (1, 2)
            assert rgba.getpixel((0, 1)) == (0, 255, 0, 255)
            sample = rgba.getpixel((0, 0))
            expected = (199, 100, 50, 128) if case == "argb" else (25, 50, 100, 128)
            assert all(abs(x-y) <= 1 for x, y in zip(sample, expected)), (case, sample)
    assert captures == ["argb", "rgba", "short", "oversized"], captures
    assert peers
    print("Game-only screenshot, format, padding, size limits and window identity verified")


if __name__ == "__main__":
    if sys.argv[1] == "--session":
        session(sys.argv[2], Path(os.environ["HOME"]))
    else:
        with tempfile.TemporaryDirectory() as root:
            env = dict(os.environ, HOME=root, XDG_DATA_HOME=root + "/data", XDG_RUNTIME_DIR=root)
            subprocess.run(["timeout", "20s", "dbus-run-session", "--", sys.executable, "-B",
                            __file__, "--session", str(Path(sys.argv[1]).resolve())], env=env, check=True)
