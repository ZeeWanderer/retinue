"""Exercise the installed layout and real offline renderer without a game or compositor."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

exe = sys.argv[1]


def run(*args, ok=True, **env):
    result = subprocess.run([exe, "preview", *args], capture_output=True, text=True,
                            env={**os.environ, "WFCOMPANION_PREVIEW_SIZE": "1280X720", **env},
                            timeout=15)
    assert (result.returncode == 0 if ok else result.returncode > 0), (args, result)
    return result.stdout.splitlines()


def image(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", data[16:24]) == (1280, 720)
    return data


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    scenarios = run("list")
    assert scenarios == ["ducat-tooltip-loading", "ducat-tooltip-unlisted", "ducat-tooltip",
                         "relic-loading", "relic-rewards", "relic-suggestions", "notification"]
    assert run("list", "--animated") == ["relic-loading", "relic-suggestions"]
    assert len(run("image", "all", root)) == len(scenarios)
    images = {name: image(root / (name + ".png")) for name in scenarios}
    assert len(set(images.values())) == len(scenarios)
    background = root / "relic-suggestions.png"
    destination = root / "nested" / "combined.png"
    run("image", "relic-rewards", "--background", background, destination)
    assert image(destination) not in images.values()
    run("image", "notification", destination, ok=False, WFCOMPANION_PREVIEW_SIZE="800x400junk")
    run("image", "relic-loading", destination, ok=False, WFCOMPANION_PREVIEW_SIZE="65535x65535")
    run("video", "notification", destination, ok=False)
    run("image", "notification", destination, "--scan", background, ok=False)
    run("image", "relic-suggestions", "--scan", background, "--era", "lith", destination, ok=False)
    run("video", "relic-loading", root / "video.webm", ok=False, WFCOMPANION_FFMPEG="/bin/false")
