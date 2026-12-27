"""Train individual client profiles and a shared profile from a GENERATE build."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


RESEARCH = Path(__file__).resolve().parents[1] / "research"
CASES = {
    "wfgui": ("foundry", "inventory", "hover", "foundry-repaint"),
    "wfcompanion": ("suggestion-scroll", "suggestion-repaint", "tooltip-move", "tooltip-price"),
    "poe2companion": ("listing-scroll", "listing-hover", "evaluate-repaint"),
}


def collect(build, directory, app, cases):
    raw = []
    for case in cases:
        path = directory / app / case
        path.mkdir(parents=True)
        env = dict(os.environ, HOME=str(path), LLVM_PROFILE_FILE=str(path / "%m-%p.profraw"))
        for key in ("CACHE", "CONFIG", "STATE", "DATA"):
            env[f"XDG_{key}_HOME"] = str(path / key.lower())
        subprocess.run([build / "test" / f"bench-{app}", "--case", case, "--samples", "96"],
                       env=env, check=True, stdout=subprocess.DEVNULL)
        files = sorted(path.glob("*.profraw"))
        if not files:
            raise ValueError(f"{app}/{case}: no profile data; rebuild with RETINUE_PGO=GENERATE")
        raw.extend(files)
    return raw


def total_count(tool, profile):
    summary = subprocess.check_output([tool, "show", "--detailed-summary", profile], text=True)
    for line in summary.splitlines():
        if line.startswith("Total count:"):
            count = int(line.split(":")[1])
            if count > 0:
                return count
    raise ValueError(f"{profile}: missing or empty counter summary")


def train(build, output):
    if output.suffix != ".profdata" or not output.is_relative_to(RESEARCH):
        raise ValueError("name a .profdata file under research/")
    identity = (build / "pgo-training.txt").read_text()
    tool = Path(identity.splitlines()[0]).with_name("llvm-profdata")
    if not tool.is_file():
        raise ValueError(f"missing Clang's matching {tool}")
    output.parent.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix=output.stem + "-", dir=output.parent))
    print(f"Training data: {directory}", flush=True)
    counts = {}
    for app, cases in CASES.items():
        raw = collect(build, directory, app, cases)
        profile = directory / f"{app}.profdata"
        # A replay's entry point and the real client both have the IR name
        # "main", but unrelated control flow. Keep the actual callees.
        subprocess.run([tool, "merge", "--failure-mode=any", "--no-function=^main$",
                        "-o", profile, *raw], check=True)
        counts[profile] = total_count(tool, profile)

    # LLVM accepts integer multipliers. Give even the largest app 100 units
    # so rounding changes each app's share by at most half a percent.
    target = 100 * max(counts.values())
    weighted = []
    for profile, count in counts.items():
        weight = round(target / count)
        print(f"{profile.stem}: {count} counts x {weight}")
        weighted.append(f"--weighted-input={weight},{profile}")
    merged = directory / "merged.profdata"
    subprocess.run([tool, "merge", "--failure-mode=any", "-o", merged, *weighted], check=True)
    merged.replace(output)
    # Keep the individual profiles usable in isolated per-product builds.
    for profile in (*counts, output):
        Path(f"{profile}.identity").write_text(identity)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        train(args.build.resolve(), args.output.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
