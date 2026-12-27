"""Measure the C++ release workloads. Only clean, tagged, isolated builds enter history."""

import argparse
from pathlib import Path
import subprocess

from history import DEFAULT_ROOT, archive
from reports import read_json
from run import catalog, finish_report, measured_config, open_report, run_once
from snapshots import prepare, release_identity


def record(destination, *, local=False):
    identity = None if local else release_identity()
    destination.mkdir(parents=True, exist_ok=False)
    roots = {suite: destination / suite for suite in catalog()["suite"]}
    prepare(roots, identity=identity)
    rounds = 8
    jobs = []
    for suite, snapshot in roots.items():
        config = measured_config(180, None, 2, suite=suite)
        job = open_report(snapshot, snapshot / "measurements", config, rounds)
        if job["report"]["suite"] != suite:
            raise ValueError(f"unexpected workload in {snapshot}")
        jobs.append(job)
    for turn in range(rounds):
        start = turn % len(jobs)
        for index, job in enumerate(jobs[start:] + jobs[:start]):
            run_once(job, position=turn * len(jobs) + index)
    for job in jobs:
        finish_report(job)
    if identity is not None:
        reports = [job["directory"] / "report.json" for job in jobs]
        origins = [read_json(path)["provenance"] for path in reports]
        if release_identity() != identity or any(p.get(k) != v for p in origins for k, v in identity.items()):
            raise ValueError("release source changed during measurement")
        for report in reports:
            print(archive(DEFAULT_ROOT, report))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    cli.add_argument("--local", action="store_true", help="Run the same matrix without a tag or history writes")
    args = cli.parse_args()
    try:
        record(args.output.resolve(), local=args.local)
    except (ValueError, KeyError, OSError, subprocess.SubprocessError) as error:
        cli.exit(1, f"{error}\n")
