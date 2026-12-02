"""Render Evaluate's replacements, a 128 ms interruption, and a collapse order control."""
import argparse
import json
import os
import shutil
import subprocess
import tempfile
from itertools import pairwise
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]


def pair(a, b, titles, ms):
    w, h = a.size
    canvas = Image.new("RGB", (w * 2 + 8, h + 28), "#181818")
    draw = ImageDraw.Draw(canvas)
    for i, (image, title) in enumerate(zip((a, b), titles)):
        x = i * (w + 8)
        draw.text((x + 6, 6), f"{title}   {ms} ms", fill="white")
        canvas.paste(image, (x, 28), image.getchannel("A"))
    return canvas


def animation(output, name, times, frames, slowdown):
    duration = [(b - a) * slowdown for a, b in pairwise(times)] + [650]
    duration[0] += 400
    frames[0].save(
        output / f"{name}.webp",
        save_all=True,
        append_images=frames[1:],
        duration=duration,
        loop=0,
        lossless=True,
        method=3,
    )


def compare(output, height):
    output.mkdir(parents=True, exist_ok=True)
    times = sorted({round(i * 1000 / 60) for i in range(61)} | {128})
    with tempfile.TemporaryDirectory(dir=output) as work:
        tmp = Path(work)
        (tmp / "samples.json").write_text(json.dumps([ms * 1000 for ms in times]))
        subprocess.run(
            ["make", "test-poe2companion", "COMPANION_TEST=--lib capture_evaluate_motion -- --ignored"],
            cwd=ROOT, env={**os.environ, "RETINUE_MOTION_DIR": str(tmp),
                           "RETINUE_MOTION_HEIGHT": str(height)}, check=True,
        )
        frames = []
        for ms in times:
            with (Image.open(tmp / f"{ms * 1000}-replace.png") as a,
                  Image.open(tmp / f"{ms * 1000}-interrupt.png") as b):
                frames.append(pair(a.convert("RGBA"), b.convert("RGBA"),
                                   ("Replacement", "Reversed at 128 ms"), ms))
        animation(output, "evaluate", times, frames, 1)
        animation(output, "evaluate-slow", times, frames, 4)
        frames.clear()
        for ms in times:
            with (Image.open(tmp / f"{ms * 1000}-collapse.png") as a,
                  Image.open(tmp / f"{ms * 1000}-swapped.png") as b):
                frames.append(pair(a.convert("RGBA"), b.convert("RGBA"),
                                   ("Results to Search", "Only paint order reversed"), ms))
        animation(output, "collapse-order", times, frames, 1)
        animation(output, "collapse-order-slow", times, frames, 4)
        shutil.copyfile(tmp / "metrics.json", output / "metrics.json")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output", type=Path, default=ROOT / "research/retinue/tests/evaluate-motion"
    )
    parser.add_argument("--height", type=int, default=1160, help="surface height in pixels")
    args = parser.parse_args()
    compare(args.output.resolve(), args.height)
