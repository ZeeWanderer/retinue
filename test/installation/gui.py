"""Exercise menu installation, upgrades and launches in an isolated XDG profile."""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time


build = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir=build) as tmp:
    root = Path(tmp)
    prefix = root / "Retinue 100% $release"
    profile = root / "test profile"
    share = profile / "data"
    config = profile / "config"
    env = dict(os.environ, HOME=str(profile), XDG_CONFIG_HOME=str(config),
               XDG_DATA_HOME=str(share), XDG_CACHE_HOME=str(profile / "cache"),
               RETINUE_SERVICE_SOCKET=str(root / "absent.sock"))
    env.pop("WAYLAND_DISPLAY", None)
    env.pop("DISPLAY", None)
    env.pop("DBUS_SESSION_BUS_ADDRESS", None)
    binary = prefix / "bin/wfgui"
    entry = share / "applications/wfgui.desktop"
    preferences = config / "retinue/games/warframe/gui.json"
    theme = share / "icons/hicolor"
    svg = theme / "scalable/apps/wfgui.svg"
    sizes = (16, 24, 32, 48, 64, 128, 256, 512)
    icons = [svg] + [theme / f"{n}x{n}/apps/wfgui.png" for n in sizes]

    def component(name):
        subprocess.run(["cmake", "--install", build, "--prefix", prefix, "--component", name],
                       check=True, stdout=subprocess.DEVNULL, timeout=10)

    def run(action, success=True):
        result = subprocess.run([prefix / "bin/retinue", "--json", "warframe", "gui", action],
                                env=env, timeout=3, text=True, capture_output=True)
        assert (result.returncode == 0) == success, (action, result)
        if success:
            answer = json.loads(result.stdout)
            assert Path(answer["desktop"]) == entry
            assert Path(answer["preferences"]) == preferences
            assert Path(answer["executable"]) == binary
            assert Path(answer["icon"]) == svg
            return answer

    component("service")
    assert not run("status")["available"]
    run("install", False)
    assert not share.exists()
    component("wfgui")
    assert run("status")["state"] == "not installed"
    assert not share.exists()
    art = prefix / "share/retinue"
    for name in ("preview", "close.png", "trace.png"):
        assert not (art / "warframe" / name).exists(), name
    ui = art / "wfgui/ui"
    assert (ui / "nav_builds.svg").is_file()
    assert not (ui / "nav_builds.png").exists()
    assert (prefix / "share/licenses/wfgui/SVG-Repo-LICENSE.txt").is_file()
    for icon in ("zoomin", "zoomout", "panel-left", "panel-right", "settings"):
        assert (ui / (icon + ".svg")).is_file(), icon
        assert not (ui / (icon + ".png")).exists(), icon
    assert len(list((art / "wfgui/market").glob("*.svg"))) == 8
    for path in (ui / "favorite.png", art / "wfgui/activity/cetus.png", art / "warframe/forma.png"):
        assert max(struct.unpack(">II", path.read_bytes()[16:24])) <= 128, path
    (ui / "unused.png").write_bytes(b"not a PNG")
    subprocess.run([binary, "--preview", os.devnull], env=env, check=True, timeout=8)
    preferences.parent.mkdir(parents=True)
    preferences.write_text('{"custom":true}')
    entry.parent.mkdir(parents=True)
    entry.write_text("[Desktop Entry]\nType=Application\nName=Other\nExec=other\n")
    assert run("status")["state"] == "unmanaged"
    run("install", False)
    run("uninstall", False)
    assert "Name=Other" in entry.read_text()
    entry.write_text("[Desktop Entry]\nType=Application\nName=wfgui\nComment=Warframe companion and planner\n"
                     "Exec=/old/bin/wfgui\nIcon=wfgui\nStartupWMClass=wfgui\n")
    assert run("status")["state"] == "needs update"
    assert run("install")["state"] == "installed"
    assert run("status")["state"] == "installed"
    assert svg.stat().st_size and svg.read_bytes() == (art / "wfgui/app/wfgui.svg").read_bytes()
    for size, icon in zip(sizes, icons[1:]):
        with icon.open("rb") as file:
            header = file.read(24)
        assert header.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", header[16:24]) == (size, size), icon
    assert 'Exec=/usr/bin/env -- "' in entry.read_text()
    assert '100%% ' in entry.read_text() and "Icon=wfgui\n" in entry.read_text()
    if shutil.which("desktop-file-validate"):
        subprocess.run(["desktop-file-validate", entry], check=True)
    previous = [file.stat().st_ino for file in [entry, *icons]]
    run("install")
    assert previous == [file.stat().st_ino for file in [entry, *icons]]
    icons[1].unlink()
    assert run("status")["state"] == "needs update"
    run("install")
    assert icons[1].is_file()
    # Exercise the installed command through the desktop parser, without a live window.
    if shutil.which("gio"):
        capture = root / "preview.desktop"
        content = entry.read_text().splitlines()
        capture.write_text("\n".join(line + " --preview settings.png --page settings" if line.startswith("Exec=")
                                     else line for line in content) + "\n")
        subprocess.run(["gio", "launch", capture], env=env, cwd=root, check=True, timeout=8)
        output = root / "settings.png"
        deadline = time.monotonic() + 5
        while not output.exists() or not output.read_bytes().endswith(b"IEND\xaeB`\x82"):
            assert time.monotonic() < deadline, "installed launcher did not render the preview"
            time.sleep(0.02)
    for _ in range(2):
        assert run("uninstall")["state"] == "not installed"
        assert not any(file.exists() for file in [entry, *icons])
    assert preferences.read_text() == '{"custom":true}'
    assert run("install")["state"] == "installed"
    subprocess.run([prefix / "bin/retinue", "warframe", "gui", "status"], env=env, check=True)
    assert preferences.read_text() == '{"custom":true}'
