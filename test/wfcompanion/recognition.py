"""Read real game frames without a compositor, game or network service."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

exe = sys.argv[1]
fixtures = Path(__file__).resolve().parents[2] / "test/wfcompanion/fixtures"


def read(stem, *args, ok=True, **extra):
    path = fixtures / f"relic_{stem}_2560x1440.jpg"
    result = subprocess.run([exe, "relic-ocr", *args, path], text=True, capture_output=True,
                            env={**os.environ, **extra}, timeout=8)
    if not ok:
        assert result.returncode == 1 and not result.stdout, result
        return
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


read("selection_lith", ok=False)
read("selection_lith", "--selection", ok=False, WFCOMPANION_TESSERACT="/bin/false")
read("rewards_4p", ok=False, WFCOMPANION_TESSERACT="/bin/true")
if not shutil.which("tesseract"):
    sys.exit(77)
for era in ["all", "lith", "meso", "neo", "axi", "requiem"]:
    assert read(f"selection_{era}", "--selection")["era"] == era, era

for players, names in enumerate([
    ["Venato Prime Blueprint"],
    ["Gyre Prime Chassis Blueprint", "2 X Forma Blueprint"],
    ["Forma Blueprint", "Bronco Prime Receiver", "Sarofang Prime Handle"],
    ["Dual Zoren Prime Handle", "Phantasma Prime Blueprint",
     "Caliban Prime Chassis Blueprint", "Cobra & Crane Prime Blade"],
], 1):
    slots = read(f"rewards_{players}p")["rewards"]
    assert [slot["name"] for slot in slots] == names, (players, slots)
