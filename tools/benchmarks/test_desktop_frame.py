import unittest

from desktop_frame import summarize


def block(case, samples):
    return {"case": case, "path": "stock", "scale_pct": 100, "samples": samples,
            "cpu_ns": 40, "live_pss_kib": 24, "initial_pss_kib": 8, "peak_rss_kib": 32}


class DesktopComparisons(unittest.TestCase):
    def test_foundry_compares_like_events_across_processes(self):
        a = block("foundry", [["open", 1, 200], ["hover", 1, 10]])
        b = block("foundry", [["open", 1, 400], ["hover", 1, 20]])
        row, = summarize([a, b])
        self.assertEqual(row["p50_p95_ns"], {"open": [300, 400], "hover": [15, 20]})
        self.assertEqual(row["live_minus_initial_pss_kib"], 16)
        with self.assertRaises(ValueError):
            summarize([a, block("foundry", list(reversed(b["samples"])))])

    def test_settings_tails_are_computed_within_each_process(self):
        a = block("modal", [[0, 10, 1], [0, 30, 1]])
        b = block("modal", [[0, 40, 1], [0, 80, 1]])
        row, = summarize([a, b])
        self.assertEqual(row["p50_p95_ns"], {"modal": [40, 55]})
        self.assertEqual(row["action_p50_p95_ns"], {"close": [25, 25], "open": [55, 55]})
        with self.assertRaises(ValueError):
            summarize([block("modal", [[0, 10, 1]])])

    def test_foundry_phases_account_for_each_frame_not_difference_of_medians(self):
        b = block("foundry", [["asset", 4, 19], ["reorder", 5, 11]])
        b.update(path="transfer-traced", phases_ns={
            "asset": {"copy": 10, "paint": 5}, "reorder": {"copy": 2, "paint": 4}})
        row, = summarize([b])
        self.assertEqual(row["phases_p50_p95_ns"]["asset"]["copy"], [10, 10])
        b["phases_ns"]["reorder"]["paint"] -= 1
        with self.assertRaises(ValueError):
            summarize([b])
