"""Run isolated desktop workloads and compare variants of the current frame renderer."""
import argparse
import json
import os
from pathlib import Path
import shutil
from statistics import median
import subprocess
import tempfile

from reports import ROOT, digest, percentile
from run import build_command, clean_environment, executable, machine


TESTS = {
    "foundry": "presentation::foundry::tests::direct_page::transfer::desktop_foundry_candidate_block",
    "settings": "presentation::settings::frame::benchmark::target::desktop_settings_candidate_block",
}


def git(tree, *args):
    return subprocess.check_output(["git", *args], cwd=tree, text=True).strip()


def current_binary():
    command = build_command({"package": "wfgui", "target": ["--bin", "wfgui"]},
                            "retinue-render/frame-lab")
    # Consume artifact paths on stdout but let Cargo report diagnostics on stderr.
    command[command.index("--message-format=json")] = "--message-format=json-render-diagnostics"
    lines = subprocess.check_output(command, cwd=ROOT, text=True).splitlines()
    return executable([json.loads(line) for line in lines if line.startswith("{")])


def summarize(blocks):
    rows = []
    for scale, case, path in sorted({(b["scale_pct"], b["case"], b["path"]) for b in blocks}):
        group = [b for b in blocks if (b["scale_pct"], b["case"], b["path"]) == (scale, case, path)]
        detail = {}
        if case == "foundry":
            events = [r[0] for r in group[0]["samples"]]
            if len(events) != len(set(events)) or any([r[0] for r in b["samples"]] != events for b in group):
                raise ValueError("Foundry traces do not share the same distinct events")
            timings = {}
            for i, event in enumerate(events):
                values = [b["samples"][i][2] for b in group]
                timings[event] = [median(values), percentile(values, .95)]
            if path.endswith("-traced"):
                detail["phases_p50_p95_ns"] = foundry_phases(group)
        else:
            frames = [[r[1] for r in b["samples"]] for b in group]
            timings = {case: [median(median(v) for v in frames),
                              median(percentile(v, .95) for v in frames)]}
        if case == "modal":
            # Both drivers keep 64 alternating frames starting at 16 (close).
            # A combined median falls between two different user actions.
            if any(not v or len(v) % 2 for v in frames):
                raise ValueError("modal trace must contain complete close/open pairs")
            detail["action_p50_p95_ns"] = {
                action: [median(median(v[offset::2]) for v in frames),
                         median(percentile(v[offset::2], .95) for v in frames)]
                for offset, action in enumerate(("close", "open"))
            }
        rows.append({**detail, "scale_pct": scale, "case": case, "path": path, "processes": len(group),
                     "p50_p95_ns": timings, "cpu_ns": median(b["cpu_ns"] for b in group),
                     "live_pss_kib": median(b["live_pss_kib"] for b in group),
                     "live_minus_initial_pss_kib": median(b["live_pss_kib"] - b["initial_pss_kib"] for b in group),
                     "peak_rss_kib": median(b["peak_rss_kib"] for b in group)})
    return rows


def foundry_phases(group):
    result = {}
    for event in ("asset", "reorder"):
        rows = []
        for b in group:
            clocks = b["phases_ns"][event]
            _, plan, end, *_ = next(r for r in b["samples"] if r[0] == event)
            if (not clocks or any(t < 0 for t in clocks.values())
                    or sum(clocks.values()) != end - plan
                    or (rows and clocks.keys() != rows[0].keys())):
                raise ValueError("incomplete Foundry output interval")
            rows.append(clocks)
        result[event] = {k: [median(v := [r[k] for r in rows]), percentile(v, .95)] for k in rows[0]}
    return result


TEXT_CONTROLS = {
    "outlines": ("settings-selected-outlines-v1", ["outlines-selected", "outlines-warm"]),
    "samples": ("settings-selected-samples-v1", ["outlines-selected", "sampled-selected"]),
    "deferred": ("settings-deferred-samples-v1", ["sampled-selected", "sampled-deferred"]),
}


def compare(binary, output, *, mode=None):
    if output.exists():
        raise FileExistsError(output)
    blocks = []
    with tempfile.TemporaryDirectory() as tmp:
        block = Path(tmp) / "block.json"
        binary = Path(shutil.copy2(binary, Path(tmp) / "benchmark"))
        binary_hash = digest(binary)
        text_control = mode in TEXT_CONTROLS
        foundry_output = mode in ("foundry-output", "foundry-copy")
        events = ["hover", "scroll", "modal", "resize"]
        for scale in [100, 120]:
            for event in (["foundry"] if foundry_output else events if text_control else ["foundry", *events]):
                page = "foundry" if event == "foundry" else "settings"
                variants = ["repair", "transfer"] if page == "foundry" else ["repair"]
                if foundry_output:
                    variants = ["transfer", "transfer-traced"]
                    if mode == "foundry-copy":
                        variants += ["transfer-rows", "transfer-rows-traced"]
                elif text_control:
                    variants += TEXT_CONTROLS[mode][1]
                rounds = 30 if mode == "foundry-copy" else 24 if page == "foundry" else 8
                for round_ in range(2 * len(variants) if text_control else rounds):
                    k = round_ % len(variants)
                    order = variants[k:] + variants[:k]
                    if round_ // len(variants) % 2:
                        order.reverse()
                    for path in order:
                        block.unlink(missing_ok=True)
                        env = {**clean_environment(), "FRAME_LAB_SCALE": str(scale), "FRAME_LAB_PATH": path,
                               "FRAME_LAB_CASE": event, "FRAME_LAB_REPORT": str(block)}
                        test = TESTS[page]
                        if path.endswith("-traced"):
                            test = test.rsplit("::", 1)[0] + "::phases::desktop_foundry_output_phases"
                        elif text_control:
                            test = test.rsplit("::", 1)[0] + "::frame_lab_settings_outline_block"
                        subprocess.run([binary, "--exact", test, "--ignored", "--test-threads=1"],
                                       cwd=ROOT, env=env, check=True, stdout=subprocess.DEVNULL, timeout=60)
                        row = json.loads(block.read_text())
                        if (row["case"], row["path"], row["scale_pct"]) != (event, path, scale):
                            raise ValueError("wrong child trace")
                        if path.endswith("-traced"):
                            payload = row["samples"]
                            row.update(samples=payload["frames"], phases_ns=payload["phases_ns"])
                        elif text_control:
                            payload = row["samples"]
                            row.update(samples=payload["warm"], products=payload["products"])
                        blocks.append({**row, "round": round_})
    workload = "foundry-output-phases-v1" if foundry_output else TEXT_CONTROLS[mode][0] if text_control else "desktop-three-targets"
    if foundry_output:
        traces = {(b["scale_pct"], b["round"], b["path"]): [r[3:] for r in b["samples"]] for b in blocks}
        if any(v != traces[s, n, "transfer"] for (s, n, p), v in traces.items()):
            raise ValueError("copy partition or phase instrumentation changed output traffic")
        if mode == "foundry-copy":
            workload = "foundry-copy-ownership-v1"
    report = {"schema": 2, "workload": workload,
              "binary_sha256": binary_hash, "head": git(ROOT, "rev-parse", "HEAD"),
              "dirty": bool(git(ROOT, "status", "--porcelain")), "machine": machine(),
              "summary": summarize(blocks), "blocks": blocks}
    with output.open("x") as f:
        json.dump(report, f, separators=(",", ":"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    compare_parser = commands.add_parser("compare")
    compare_parser.add_argument("output", type=Path)
    compare_parser.add_argument("--binary", type=Path)
    modes = compare_parser.add_mutually_exclusive_group()
    for name in (*TEXT_CONTROLS, "foundry-output", "foundry-copy"):
        modes.add_argument(f"--{name}", dest="mode", action="store_const", const=name)
    commands.add_parser("summary").add_argument("report", type=Path)
    args = parser.parse_args()
    if args.action == "compare":
        compare(args.binary or current_binary(), args.output, mode=args.mode)
    else:
        print(json.dumps(summarize(json.loads(args.report.read_text())["blocks"]), indent=2))
