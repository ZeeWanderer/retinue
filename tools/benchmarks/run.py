#!/usr/bin/env python3
"""Measure frozen benchmark snapshots in fresh processes."""

import argparse
from datetime import datetime, timezone
import itertools
import json
import os
from pathlib import Path
import platform
import resource
import subprocess
import sys
import tempfile
import time
import uuid

from reports import ROOT, SCHEMA, digest, normalize, numbers, validate_report, write_json
from snapshots import EXECUTABLE, SUITE, catalog, load_snapshot, prepare, verify_snapshot

MEASURE_ENV = ("LD_PRELOAD", "LD_LIBRARY_PATH", "MALLOC_CONF", "MALLOC_ARENA_MAX",
               "MIMALLOC_VERBOSE", "MIMALLOC_PURGE_DELAY")


def clean_environment():
    return {k: v for k, v in os.environ.items()
            if not k.startswith(("RETINUE_BENCH_", "GUI_BENCH_", "RETINUE_REPAIR_"))}


def machine():
    cpu = next((line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                if line.startswith("model name")), platform.machine())
    governors = {p.read_text().strip() for p in Path("/sys/devices/system/cpu").glob(
        "cpu*/cpufreq/scaling_governor")}
    return {"host": platform.node(), "kernel": platform.release(), "cpu": cpu,
            "affinity": sorted(os.sched_getaffinity(0)), "governors": sorted(governors),
            "locale": {k: os.environ.get(k, "") for k in ("LANG", "LC_ALL", "TZ")},
            "allocator_environment": {k: os.environ.get(k, "") for k in MEASURE_ENV}}


def measured_config(samples, scales, buffers, cases=(), *, suite=SUITE, sizes=None):
    spec = catalog()["suite"][suite]
    known = spec["cases"] + spec.get("optional_cases", [])
    if scales is None:
        scales = spec["scales"]
    if sizes is None:
        sizes = spec["sizes"]
    if not sizes or len(set(sizes)) != len(sizes):
        raise ValueError("expected unique output sizes")
    for size in sizes:
        w, h = map(int, size.split("x"))
        if not 800 <= w <= 3840 or not 480 <= h <= 2160:
            raise ValueError("expected output size within 800x480 to 3840x2160")
    if not scales or len(set(scales)) != len(scales) or not all(90 <= s <= 200 for s in scales):
        raise ValueError("expected unique scales in 90..200")
    if not 1 <= samples <= 10000 or buffers not in (1, 2, 3):
        raise ValueError("expected 1..10000 samples and 1..3 buffers")
    if len(set(cases)) != len(cases) or not set(cases) <= set(known):
        raise ValueError("unknown or duplicate case")
    return {"buffers": buffers, "scales": scales, "samples": samples, "hz": spec["hz"], "sizes": sizes,
            "cases": list(cases or spec["cases"]), "warmup": 24, "cache": "fresh-process-and-xdg-per-case"}


def open_report(snapshot_path, destination, config, repeats):
    root, destination = snapshot_path.resolve(), destination.resolve()
    snapshot = load_snapshot(root)
    if repeats < 1 or not set(config["cases"]) <= set(snapshot["cases"]):
        raise ValueError("expected positive repeats and cases supported by the snapshot")
    destination.mkdir(parents=True, exist_ok=False)
    compatibility = {k: snapshot[k] for k in ("workload", "adapter", "fixture_sha256", "assets_sha256", "build")}
    report = {"schema": SCHEMA, "suite": snapshot["suite"], "purpose": "regression",
              "id": uuid.uuid4().hex, "created_at": datetime.now(timezone.utc).isoformat(),
              "environment": "headless", "state": "recording", "expected_runs": repeats,
              "provenance": snapshot["provenance"], "machine": machine(),
              "compatibility": {**compatibility, "config": config}, "runs": []}
    return {"snapshot": snapshot, "root": root, "directory": destination, "report": report}


def run_once(job, *, position=None):
    directory, report, root = job["directory"], job["report"], job["root"]
    config = report["compatibility"]["config"]
    index = len(report["runs"])
    cases = list(itertools.product(config["cases"], config["scales"], config["sizes"]))
    if index % 2:
        cases.reverse()
    # Keep compilation, verification and report work outside child usage.
    start = time.monotonic()
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    rows = []
    for name, scale, size in cases:
        with tempfile.TemporaryDirectory(dir=directory) as home:
            env = clean_environment()
            env["HOME"] = home
            for key in ("CACHE", "CONFIG", "STATE", "DATA"):
                env[f"XDG_{key}_HOME"] = str(Path(home, key.lower()))
            rows.append(frame_case(root / EXECUTABLE, name, scale, size, config["buffers"], config["samples"], env))
    end = resource.getrusage(resource.RUSAGE_CHILDREN)
    elapsed = time.monotonic() - start
    if machine() != report["machine"]:
        raise ValueError("machine configuration changed while measuring")
    verify_snapshot(root, job["snapshot"])
    raw_path = directory / f"run-{index + 1:02d}.json"
    write_json(raw_path, rows, exclusive=True)
    run = {"raw": raw_path.name, "raw_sha256": digest(raw_path),
           "elapsed_seconds": elapsed, "load_average": os.getloadavg(),
           "cpu_seconds": (end.ru_utime - usage.ru_utime) + (end.ru_stime - usage.ru_stime),
           "involuntary_switches": end.ru_nivcsw - usage.ru_nivcsw,
           "cases": normalize(rows, report["compatibility"]["adapter"])}
    if position is not None:
        run["position"] = position
    report["runs"].append(run)
    validate_report(report, complete=False)
    write_json(directory / "report.json", report)
    print(f"{report['suite']}: run {index + 1}, {len(rows)} cases", flush=True)


def measure(snapshot, output, config, repeats):
    job = open_report(snapshot, output, config, repeats)
    for _ in range(repeats):
        run_once(job)
    finish_report(job)
    return job["directory"] / "report.json"


def balanced_order(rounds, *, control=False):
    if control:
        if rounds % 6:
            raise ValueError("--control needs a multiple of 6 rounds to balance all orders")
        orders = list(itertools.permutations(range(3))) * (rounds // 6)
        return list(itertools.chain.from_iterable(orders))
    return [label for index in range(rounds) for label in ((0, 1) if index % 2 == 0 else (1, 0))]


def measure_pair(jobs, order):
    for field in ("suite", "compatibility", "machine"):
        if any(job["report"][field] != jobs[0]["report"][field] for job in jobs[1:]):
            raise ValueError(f"incompatible {field}; refusing paired timing")
    pair_id = uuid.uuid4().hex
    for job in jobs:
        job["report"].update(pair_id=pair_id, round_size=len(jobs))
    for position, index in enumerate(order):
        run_once(jobs[index], position=position)
    for job in jobs:
        finish_report(job)


def finish_report(job):
    report = job["report"]
    report["state"] = "complete"
    report["completed_at"] = datetime.now(timezone.utc).isoformat()
    validate_report(report)
    write_json(job["directory"] / "report.json", report)
    print(job["directory"] / "report.json")


def frame_case(binary, case, scale, size, buffers, count, env):
    w, h = size.split("x")
    raw = subprocess.check_output([binary, "--case", case, "--scale", str(scale), "--width", w, "--height", h,
                                   "--buffers", str(buffers), "--samples", str(count)],
                                  cwd=ROOT, env=env, timeout=120)
    rows = json.loads(raw)
    if len(rows) != 1 or not isinstance(rows[0], dict):
        raise ValueError("expected one frame case")
    row = rows[0]
    if (row["width"], row["height"]) != (int(w), int(h)):
        raise ValueError("unexpected backing size")
    if (row["case"], row["scale"], row["mode"], len(row["samples"])) != (case, scale, buffers, count):
        raise ValueError("unexpected frame workload")
    if numbers([row["first_frame_ms"]])[0] == 0:
        raise ValueError("missing first frame duration")
    if row["repair_source"] != "accepted-damage-union":
        raise ValueError("unexpected repair source")
    extent = int(w) * int(h)
    repaint = case.endswith("-repaint")
    for frame in row["samples"]:
        total, *phases = numbers(frame[k + "_ms"] for k in ("total", "input", "update", "submit", "wait", "finish"))
        if abs(sum(phases) - total) > 1e-6:
            raise ValueError("frame phases did not partition frame time")
        damage, repair = frame["damage_pixels"], frame["repair_pixels"]
        if type(damage) is not int or type(repair) is not int or not 0 <= damage <= repair <= extent:
            raise ValueError("invalid damage or repair area")
        if repaint and repair != extent:
            raise ValueError("forced repaint did not repair the backing")
        if buffers == 1 and not repaint and repair != damage:
            raise ValueError("single-buffer repair differs from damage")
        if type(frame["presented"]) is not bool:
            raise ValueError("invalid presentation flag")
        if not frame["presented"]:
            if case not in ("idle", "detent") or repair or any(frame[k] for k in ("submit_ms", "wait_ms", "finish_ms")):
                raise ValueError("unexpected work on a no-frame tick")
        elif case == "idle":
            raise ValueError("idle presented a frame")
    if not repaint and case != "idle" and not any(frame["damage_pixels"] for frame in row["samples"]):
        raise ValueError("scripted workload produced no visible change")
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list", help="List maintained workloads")
    snapshot = commands.add_parser("snapshot", help="Build and freeze a local C++ replay and its assets")
    snapshot.add_argument("destination", type=Path)
    snapshot.add_argument("--suite", choices=catalog()["suite"], default=SUITE)
    for name, help_text in (("desktop", "Build and measure the working tree"),
                            ("record", "Measure a frozen replay"),
                            ("pair", "Interleave two frozen builds (ABBA)")):
        sub = commands.add_parser(name, help=help_text)
        if name == "record":
            sub.add_argument("snapshot", type=Path)
        if name == "pair":
            sub.add_argument("before", type=Path)
            sub.add_argument("after", type=Path)
            sub.add_argument("--control", action="store_true", help="Repeat the baseline; use a multiple of 6 rounds")
        sub.add_argument("--output", type=Path, required=True)
        sub.add_argument("--repeats", type=int, help="Process rounds (default: 7, or 12 with --control)")
        sub.add_argument("--samples", type=int, default=180)
        sub.add_argument("--scales", nargs="+", type=int)
        sub.add_argument("--sizes", nargs="+", metavar="WIDTHxHEIGHT")
        sub.add_argument("--buffers", type=int, choices=(1, 2, 3), default=2)
        sub.add_argument("--cases", nargs="+", default=[])
    args = parser.parse_args()
    try:
        if args.command == "list":
            for name, spec in catalog()["suite"].items():
                print(name, spec["description"])
                if spec.get("optional_cases"):
                    print("  Optional --cases:", *spec["optional_cases"])
            return 0
        if args.command == "snapshot":
            prepare({args.suite: args.destination.resolve()})
            return 0
        suite = SUITE
        if args.command != "desktop":
            snapshot = args.before if args.command == "pair" else args.snapshot
            suite = load_snapshot(snapshot)["suite"]
        config = measured_config(args.samples, args.scales, args.buffers, args.cases, suite=suite, sizes=args.sizes)
        repeats = args.repeats
        if repeats is None:
            repeats = 12 if args.command == "pair" and args.control else 7
        if args.command == "pair":
            order = balanced_order(repeats, control=args.control)
            inputs = [(args.before, "before"), (args.after, "after")]
            if args.control:
                inputs.append((args.before, "control"))
            args.output.mkdir(parents=True, exist_ok=False)
            jobs = [open_report(path, args.output / label, config, repeats) for path, label in inputs]
            measure_pair(jobs, order)
        elif args.command == "record":
            measure(args.snapshot, args.output, config, repeats)
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
                root = Path(temp).resolve() / "snapshot"
                prepare({suite: root})
                measure(root, args.output, config, repeats)
    except (ValueError, KeyError, OSError, subprocess.SubprocessError) as error:
        print(f"invalid: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
