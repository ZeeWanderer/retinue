import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from reports import fixture_digest, normalize, read_json
from run import frame_case
from run import balanced_order, clean_environment, measure_pair, measured_config, open_report, run_once
from snapshots import EXECUTABLE, SUITE, catalog, freeze


class RunnerTests(unittest.TestCase):
    def test_desktop_verify_frame_count_boundaries_and_wait_time(self):
        row = {"width": 1600, "height": 950, "case": "foundry", "scale": 120, "mode": 2, "peak_rss_kib": 500,
               "first_frame_ms": 3, "repair_source": "accepted-damage-union",
               "samples": [dict(total_ms=1, input_ms=.1, update_ms=.1, submit_ms=.1,
                                wait_ms=.6, finish_ms=.1, damage_pixels=16, repair_pixels=25,
                                presented=True, layer_bytes=120)]}
        with patch("run.subprocess.check_output"), patch("run.json.loads", return_value=[row]):
            args = (Path("exe"), "foundry", 120, "1600x950", 2)
            result = frame_case(*args, 1, {})
            metrics = next(iter(normalize([result], "gui").values()))["metrics"]
            self.assertEqual(metrics["wait_ms_p95"], .6)
            self.assertEqual(metrics["peak_rss_kib"], 500)
            self.assertEqual(metrics["peak_layer_bytes"], 120)
            self.assertEqual(metrics["mean_damage_pixels"], 16)
            self.assertEqual(metrics["mean_repair_pixels"], 25)
            self.assertEqual(metrics["first_frame_ms"], 3)
            self.assertEqual(metrics["frame_p95_ms"], metrics["tick_p95_ms"])
            row["first_frame_ms"] = 0
            with self.assertRaisesRegex(ValueError, "first frame"):
                frame_case(*args, 1, {})
            row["first_frame_ms"] = 3
            for invalid in (15, 1600 * 950 + 1, True):
                row["samples"][0]["repair_pixels"] = invalid
                with self.assertRaisesRegex(ValueError, "repair area"):
                    frame_case(*args, 1, {})
            row["samples"][0]["repair_pixels"] = 25
            row["samples"][0]["damage_pixels"] = 0
            with self.assertRaisesRegex(ValueError, "no visible change"):
                frame_case(*args, 1, {})
            with self.assertRaisesRegex(ValueError, "workload"):
                frame_case(*args, 2, {})
            row["samples"][0]["wait_ms"] = .5
            with self.assertRaisesRegex(ValueError, "partition"):
                frame_case(*args, 1, {})

    def test_no_frame_ticks_and_forced_repairs(self):
        quiet = dict(total_ms=.2, input_ms=.1, update_ms=.1, submit_ms=0, wait_ms=0, finish_ms=0,
                     damage_pixels=0, repair_pixels=0, presented=False, layer_bytes=100)
        drawn = dict(quiet, total_ms=1, wait_ms=.8, presented=True, damage_pixels=10, repair_pixels=12)

        def check(name, *ticks, buffers=2):
            row = dict(width=1600, height=950, case=name, scale=200, mode=buffers, samples=list(ticks),
                       first_frame_ms=3, repair_source="accepted-damage-union", process_cpu_ms_per_tick=.3)
            with patch("run.subprocess.check_output"), patch("run.json.loads", return_value=[row]):
                raw = frame_case(Path("exe"), name, 200, "1600x950", buffers, len(ticks), {})
            return next(iter(normalize([raw], "gui").values()))

        idle = check("idle", quiet)
        self.assertEqual(idle["frame_samples"], 0)
        self.assertEqual(idle["metrics"]["tick_p95_ms"], .2)
        self.assertNotIn("frame_p95_ms", idle["metrics"])
        self.assertNotIn("wait_ms_p95", idle["metrics"])
        mixed = check("detent", quiet, drawn, quiet)
        self.assertEqual((mixed["frame_samples"], mixed["tick_samples"]), (1, 3))
        self.assertEqual(mixed["metrics"]["frame_p50_ms"], 1)
        self.assertEqual(mixed["metrics"]["tick_p50_ms"], .2)
        self.assertEqual(mixed["metrics"]["no_frame_ticks"], 2)
        self.assertEqual(mixed["metrics"]["process_cpu_ms_per_tick"], .3)
        self.assertNotEqual(mixed["work"], check("detent", drawn, quiet, quiet)["work"])
        self.assertNotEqual(mixed["work"], check("detent", quiet, dict(drawn, first=8), quiet)["work"])
        self.assertEqual(mixed["work"], check("detent", quiet, dict(drawn, repair_pixels=20), quiet)["work"])
        with self.assertRaisesRegex(ValueError, "idle presented"):
            check("idle", drawn)
        with self.assertRaisesRegex(ValueError, "no-frame"):
            check("foundry", quiet, drawn)
        with self.assertRaisesRegex(ValueError, "no-frame"):
            check("detent", dict(quiet, repair_pixels=1), drawn)
        with self.assertRaisesRegex(ValueError, "forced repaint"):
            check("foundry-repaint", drawn)
        with self.assertRaisesRegex(ValueError, "single-buffer"):
            check("foundry", drawn, buffers=1)
        check("foundry", dict(drawn, repair_pixels=10), buffers=1)
        check("foundry-repaint", dict(drawn, damage_pixels=0, repair_pixels=1600 * 950), buffers=1)

    def test_pair_preserves_round_and_position_in_each_report(self):
        jobs = [{"report": {"suite": "test", "machine": {}, "compatibility": {}}} for _ in range(2)]
        with patch("run.run_once") as run, patch("run.finish_report"):
            measure_pair(jobs, balanced_order(2))
        self.assertEqual(jobs[0]["report"]["pair_id"], jobs[1]["report"]["pair_id"])
        self.assertEqual([call.kwargs["position"] for call in run.call_args_list], list(range(4)))
        self.assertEqual([call.args[0] is jobs[0] for call in run.call_args_list], [True, False, False, True])

    def test_control_balances_all_six_orders(self):
        jobs = [{"report": {"suite": "test", "machine": {}, "compatibility": {}}} for _ in range(3)]
        with patch("run.run_once") as run, patch("run.finish_report"):
            with self.assertRaisesRegex(ValueError, "multiple of 6"):
                balanced_order(8, control=True)
            measure_pair(jobs, balanced_order(12, control=True))
        self.assertTrue(all(job["report"]["round_size"] == 3 for job in jobs))
        calls = [id(call.args[0]) for call in run.call_args_list]
        orders = [tuple(calls[i:i+3]) for i in range(0, len(calls), 3)]
        self.assertEqual(len(set(orders)), 6)
        self.assertEqual(orders[:6], orders[6:])
        self.assertTrue(all(set(order) == set(map(id, jobs)) for order in orders))

    def test_balanced_order(self):
        self.assertEqual(balanced_order(4), [0, 1, 1, 0, 0, 1, 1, 0])

    def test_ambient_experiment_knobs_do_not_leak(self):
        with patch.dict(os.environ, {"GUI_BENCH_LIVE": "1", "RETINUE_BENCH_NO_LAYERS": "1",
                                     "PATH": "keep"}):
            env = clean_environment()
            self.assertEqual(env["PATH"], "keep")
            self.assertNotIn("GUI_BENCH_LIVE", env)
            self.assertNotIn("RETINUE_BENCH_NO_LAYERS", env)

    def test_invalid_measurement_settings(self):
        for args in [(0, [100], 2), (1, [], 2), (1, [201], 2), (1, [120, 120], 2),
                     (1, [100], 4), (1, [100], 1, ["typo"]), (1, [120], 2, ["hover", "hover"])]:
            with self.subTest(args=args), self.assertRaises(ValueError):
                measured_config(*args)

    def test_optional_desktop_controls_do_not_expand_release(self):
        self.assertEqual(len(measured_config(180, None, 2)["cases"]), 10)
        with tempfile.TemporaryDirectory() as temp:
            root = self.freeze_build(Path(temp))
            for name in ("idle", "detent"):
                config = measured_config(180, [200], 2, [name])
                self.assertEqual(config["cases"], [name])
                open_report(root, root / name, config, 1)
                with self.assertRaises(ValueError):
                    measured_config(180, [100], 2, [name], suite="warframe-frames")

    def freeze_build(self, root):
        build = root / "build"
        binary = build / "test" / catalog()["suite"][SUITE]["target"]
        binary.parent.mkdir(parents=True)
        binary.write_bytes(b"replay")
        for name in catalog()["suite"][SUITE]["resources"]:
            resource = build / "share/retinue" / name
            resource.mkdir(parents=True)
            (resource / "fixture").write_bytes(b"assets")
        frozen = root / "snapshot"
        with patch("snapshots.output", side_effect=["Linker: LLD 23", "Clang 23"]):
            freeze(build, frozen, {"dirty": None}, SUITE)
        return frozen

    def test_snapshot_is_verified_and_output_never_overwritten(self):
        with tempfile.TemporaryDirectory() as temp:
            root = self.freeze_build(Path(temp))
            config = measured_config(1, [100], 2, ["hover"])
            report = open_report(root, root / "results", config, 7)["report"]
            self.assertEqual(report["state"], "recording")
            self.assertEqual(len(report["id"]), 32)
            self.assertTrue(report["created_at"].endswith("+00:00"))
            with self.assertRaises(FileExistsError):
                open_report(root, root / "results", config, 7)
            (root / EXECUTABLE).write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "binary changed"):
                open_report(root, root / "new", config, 7)

    def test_asset_change_during_replay_rejects_the_run(self):
        with tempfile.TemporaryDirectory() as temp:
            root = self.freeze_build(Path(temp))
            job = open_report(root, root / "results", measured_config(1, [100], 2), 1)
            (root / "share/retinue/fonts/fixture").write_bytes(b"changed")
            with patch("run.frame_case"), self.assertRaisesRegex(ValueError, "assets changed"):
                run_once(job)
            self.assertFalse((root / "results/report.json").exists())

    def test_case_order_and_homes_are_independent(self):
        with tempfile.TemporaryDirectory() as temp:
            root = self.freeze_build(Path(temp))
            job = open_report(root, root / "results", measured_config(1, [100, 120], 2, ["hover"]), 2)
            calls = []

            def replay(binary, case, scale, size, buffers, samples, env):
                calls.append((scale, env["XDG_CONFIG_HOME"]))
                return {"case": case, "scale": scale, "mode": buffers, "samples": [{"total_ms": 1}]}

            with patch("run.frame_case", side_effect=replay):
                run_once(job)
                run_once(job)
            self.assertEqual([item[0] for item in calls], [100, 120, 120, 100])
            self.assertEqual(len({item[1] for item in calls}), 4)
            report = read_json(root / "results/report.json")
            self.assertEqual(len(report["runs"]), 2)
            self.assertIn("involuntary_switches", report["runs"][0])


class CatalogTests(unittest.TestCase):
    def test_maintained_fixtures_exist_and_are_fingerprinted(self):
        for name, suite in catalog()["suite"].items():
            with self.subTest(suite=name):
                self.assertEqual(len(fixture_digest(suite["fixtures"])), 64)
                self.assertGreater(suite["workload"], 0)

    def test_missing_fixture_pattern_is_an_error(self):
        with self.assertRaises(ValueError):
            fixture_digest(["no-such-fixture/*.json"])


if __name__ == "__main__":
    unittest.main()
