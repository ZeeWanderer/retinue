#!/usr/bin/env python3
"""Compare independent process runs, not correlated frames within one run."""

import argparse
import fnmatch
import math
import random
import statistics
import sys
import tomllib

from reports import read_json, validate_report, write_json


EXIT = {"pass": 0, "regression": 1, "invalid": 2, "inconclusive": 3}


def paired_runs(before, after, control=None):
    if not before.get("pair_id") or before["pair_id"] != after.get("pair_id"):
        if control is not None:
            raise ValueError("control requires one paired measurement")
        return False
    reports = [before, after]
    if control is not None:
        sha = before.get("provenance", {}).get("binary_sha256")
        if not sha or sha != control.get("provenance", {}).get("binary_sha256"):
            raise ValueError("control binary differs from baseline")
        if before["pair_id"] != control.get("pair_id"):
            raise ValueError("control is from a different measurement")
        reports.append(control)
    width = len(reports)
    if any(report.get("round_size", 2) != width for report in reports):
        raise ValueError("wrong paired round size; include --control for three-run rounds")
    if any(len(report["runs"]) != len(before["runs"]) for report in reports):
        raise ValueError("incomplete paired measurement")
    for i, runs in enumerate(zip(*(report["runs"] for report in reports))):
        if {r.get("position") for r in runs} != set(range(width * i, width * (i + 1))):
            raise ValueError("mismatched paired run positions")
    return True


def interval(before, after, seed=0, *, paired=False):
    rng = random.Random(seed)
    if paired:
        differences = [b - a for a, b in zip(before, after, strict=True)]
        deltas = sorted(statistics.mean(rng.choices(differences, k=len(differences)))
                        for _ in range(4000))
    else:
        deltas = sorted(statistics.mean(rng.choices(after, k=len(after)))
                        - statistics.mean(rng.choices(before, k=len(before)))
                        for _ in range(4000))
    return deltas[100], deltas[3899]


def rule_for(policy, suite, case):
    rules = [rule for rule in policy["rule"]
             if rule["suite"] == suite and (case == rule["case"] or fnmatch.fnmatchcase(case, rule["case"]))]
    if len(rules) != 1:
        raise ValueError(f"expected exactly one policy rule for {suite}: {case}")
    rule = rules[0]
    for field in ("relative", "absolute"):
        value = rule[field]
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
            raise ValueError(f"invalid {field} tolerance")
    if rule["relative"] == rule["absolute"] == 0:
        raise ValueError("policy needs a practical nonzero tolerance")
    return rule


def compare(before, after, policy, *, control=None):
    reports = [before, after] if control is None else [before, after, control]
    old, *others = map(validate_report, reports)
    if policy["schema"] != 1:
        raise ValueError("unsupported policy schema")
    for field in ("suite", "compatibility", "machine"):
        if any(before[field] != report[field] for report in reports[1:]):
            raise ValueError(f"incompatible {field}")
    if any(old.keys() != other.keys() for other in others):
        raise ValueError("missing or added cases; review the workload before comparison")
    paired = paired_runs(before, after, control)
    minimum_runs = policy.get("minimum_runs", 7)
    if not isinstance(minimum_runs, int) or minimum_runs < 7:
        raise ValueError("minimum_runs must be at least 7 independent processes")
    rows = []
    for key in sorted(old):
        for field in ("actual_threads", "work"):
            if any(old[key][field] != other[key][field] for other in others):
                raise ValueError(f"incompatible {field}: {key}")
        rule = rule_for(policy, before["suite"], key)
        metric = rule["metric"]
        a = [r["cases"][key]["metrics"][metric] for r in before["runs"]]
        b = [r["cases"][key]["metrics"][metric] for r in after["runs"]]
        enough = min(len(a), len(b)) >= minimum_runs
        if metric.startswith(("frame_", "tick_")):
            unit = metric.split("_", 1)[0]
            required = rule.get(f"minimum_{unit}s", 60)
            if not isinstance(required, int) or required < 30:
                raise ValueError(f"minimum_{unit}s must be at least 30")
            enough &= all(r["cases"][key][f"{unit}_samples"] >= required
                          for report in reports for r in report["runs"])
        control_interval = None
        if control is not None:
            repeated = [r["cases"][key]["metrics"][metric] for r in control["runs"]]
            control_interval = interval(a, repeated, paired=True) if enough else (None, None)
            # Keep each round as one observation, even with two baseline runs.
            a = [(x + y) / 2 for x, y in zip(a, repeated, strict=True)]
        baseline, candidate = statistics.mean(a), statistics.mean(b)
        tolerance = max(rule["absolute"], baseline * rule["relative"])
        low, high = interval(a, b, paired=paired) if enough else (None, None)
        repeatable = control_interval is None or (enough and all(abs(x) <= tolerance for x in control_interval))
        verdict = ("inconclusive" if not enough or not repeatable
                   else "regression" if low > tolerance
                   else "pass" if high <= tolerance else "inconclusive")
        rows.append({"case": key, "metric": metric, "before": baseline, "after": candidate,
                     "tolerance": tolerance, "delta_interval_95": [low, high], "verdict": verdict})
        if control_interval is not None:
            rows[-1].update(control_interval_95=list(control_interval), repeatable=repeatable if enough else None)
    verdict = ("regression" if any(r["verdict"] == "regression" for r in rows)
               else "inconclusive" if any(r["verdict"] == "inconclusive" for r in rows) else "pass")
    return {"verdict": verdict, "paired": paired, "cases": rows}


def show_interval(bounds):
    low, high = bounds
    if low is None:
        return "insufficient samples"
    return f"[{low:+.4g}, {high:+.4g}]"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", help="Baseline report.json (never modified)")
    parser.add_argument("after", help="Candidate report.json")
    parser.add_argument("--control", help="Duplicate baseline report.json from pair --control")
    parser.add_argument("--policy", required=True, help="Reviewed TOML tolerances in metric units")
    parser.add_argument("--output", help="Optional machine-readable verdict")
    args = parser.parse_args()
    try:
        with open(args.policy, "rb") as stream:
            policy = tomllib.load(stream)
        result = compare(read_json(args.before), read_json(args.after), policy,
                         control=read_json(args.control) if args.control else None)
    except (ValueError, KeyError, TypeError, OSError) as error:
        result = {"verdict": "invalid", "reason": str(error)}
    if args.output:
        try:
            write_json(args.output, result, exclusive=True)
        except OSError as error:
            result = {"verdict": "invalid", "reason": str(error)}
    print(result["verdict"] + (": " + result["reason"] if "reason" in result else ""))
    for row in result.get("cases", []):
        print(f"{row['verdict']:12} {row['case']} {row['metric']}: "
              f"{row['before']:.4g} -> {row['after']:.4g} "
              f"(allowed +{row['tolerance']:.4g}, 95% delta {show_interval(row['delta_interval_95'])})")
        if "control_interval_95" in row:
            status = {True: "within tolerance", False: "too noisy", None: "untested"}[row["repeatable"]]
            print(f"             A/A 95% delta {show_interval(row['control_interval_95'])}: {status}")
    return EXIT[result["verdict"]]


if __name__ == "__main__":
    sys.exit(main())
