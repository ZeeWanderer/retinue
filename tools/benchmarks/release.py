"""Record the release history workloads serially at their established settings."""

import argparse
from pathlib import Path
import subprocess
import sys

from history import DEFAULT_ROOT, archive
from reports import ROOT, read_json
from run import output


# suite, participants, independent runs, selected cases (empty means the entire suite)
WORKLOADS = (
    ("gui-execution", 4, 8, "foundry-repaint-desktop,foundry-reflow-desktop,foundry-scroll-desktop,relic-scroll-desktop"),
    ("gui-foundry", 4, 8, ""),
    ("gui-relics", 4, 8, ""),
    ("gui-rails", 4, 8, ""),
    ("gui-drag", 4, 12, ""),
    ("wf-overlay", 2, 8, ""),
    ("poe2-overlay", 4, 8, ""),
)


def release_identity():
    if output(["git", "status", "--porcelain"]):
        raise ValueError("release benchmarks require a clean checkout")
    revision = output(["git", "rev-parse", "HEAD"])
    version = (ROOT / "VERSION").read_text().strip()
    if f"v{version}" not in output(["git", "tag", "--points-at", revision]).splitlines():
        raise ValueError(f"release history requires v{version} on the measured commit; use make bench-checkpoint for pre-tag trials")
    return revision, version, False


def record(destination, *, local=False):
    identity = None if local else release_identity()
    destination.mkdir(parents=True, exist_ok=False)
    reports = []
    for index, (suite, threads, repeats, cases) in enumerate(WORKLOADS, 1):
        path = destination / suite
        print(f"Release workload {index}/{len(WORKLOADS)}: {suite}", flush=True)
        subprocess.run([sys.executable, str(Path(__file__).with_name("run.py")), "record", suite,
                        "--threads", str(threads), "--repeats", str(repeats), "--samples", "120",
                        "--cases", cases, "--output", str(path)], cwd=ROOT, check=True)
        report = path / "measurements/report.json"
        if identity is not None:
            provenance = read_json(report)["provenance"]
            if (provenance["revision"], provenance["version"], provenance["dirty"]) != identity:
                raise ValueError(f"{suite}: release source changed during measurement")
            reports.append(report)
    # Archiving earlier would dirty the checkout for the remaining snapshots.
    for report in reports:
        print(archive(DEFAULT_ROOT, report))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    cli.add_argument("--local", action="store_true", help="Run the same matrix without a tag or history writes")
    args = cli.parse_args()
    try:
        record(args.output.resolve(), local=args.local)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        cli.exit(1, f"{error}\n")
