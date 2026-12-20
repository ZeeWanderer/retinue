"""Record the release history workloads serially at their established settings."""

import argparse
from pathlib import Path
import subprocess

from history import DEFAULT_ROOT, archive
from reports import ROOT
from run import catalog, finish_report, measured_config, open_report, output, prepare, run_once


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
    snapshots = []
    suites = catalog()["suite"]
    for index, (suite, threads, repeats, cases) in enumerate(WORKLOADS, 1):
        path = destination / suite
        print(f"Prepare workload {index}/{len(WORKLOADS)}: {suite}", flush=True)
        args = argparse.Namespace(threads=threads, repeats=repeats, samples=120, hz=0, cases=cases, timeout=600)
        config = measured_config(args, suites[suite])
        snapshots.append((prepare(suite, path / "snapshot"), path / "measurements", config, repeats))
    jobs = [open_report(*snapshot) for snapshot in snapshots]
    for job in jobs:
        if identity is not None:
            provenance = job["report"]["provenance"]
            if (provenance["revision"], provenance["version"], provenance["dirty"]) != identity:
                raise ValueError(f"{job['report']['suite']}: release source changed during preparation")

    # Spread each suite across the session rather than timing it just after its own build.
    position = 0
    for turn in range(max(job["report"]["expected_runs"] for job in jobs)):
        remaining = [job for job in jobs if turn < job["report"]["expected_runs"]]
        start = turn % len(remaining)
        for job in remaining[start:] + remaining[:start]:
            run_once(job, position=position)
            position += 1
    for job in jobs:
        finish_report(job)
    if identity is not None:
        if release_identity() != identity:
            raise ValueError("release source changed during measurement")
        for job in jobs:
            print(archive(DEFAULT_ROOT, job["directory"] / "report.json"))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    cli.add_argument("--local", action="store_true", help="Run the same matrix without a tag or history writes")
    args = cli.parse_args()
    try:
        record(args.output.resolve(), local=args.local)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        cli.exit(1, f"{error}\n")
