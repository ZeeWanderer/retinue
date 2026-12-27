"""Summarize archived per-event desktop traces."""
from statistics import median

from reports import percentile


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
