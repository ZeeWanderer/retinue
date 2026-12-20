import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import release
from run import catalog


class ReleaseTests(unittest.TestCase):
    def test_local_matrix_runs_release_settings_without_tag_or_archive(self):
        def job(snapshot, path, config, repeats):
            return {"directory": path, "report": {"suite": snapshot.parent.name,
                    "expected_runs": repeats, "config": config}}

        with tempfile.TemporaryDirectory() as temp, patch.object(release, "release_identity") as gate, \
                patch.object(release, "prepare", side_effect=lambda name, dest: dest) as prepare, \
                patch.object(release, "open_report", side_effect=job) as opened, \
                patch.object(release, "finish_report") as finish, patch.object(release, "run_once") as run, \
                patch.object(release, "archive") as archive:
            root = Path(temp) / "out"
            calls = []

            def measure(job, position):
                self.assertEqual(prepare.call_count, len(release.WORKLOADS))
                self.assertEqual(position, len(calls))
                calls.append(job["report"]["suite"])

            run.side_effect = measure
            release.record(root, local=True)
            self.assertEqual(finish.call_count, len(release.WORKLOADS))
            names = [w[0] for w in release.WORKLOADS]
            self.assertEqual(calls[:len(names)], names)
            self.assertEqual(calls[len(names):2*len(names)], names[1:] + names[:1])
            for args, (name, threads, repeats, cases) in zip(opened.call_args_list, release.WORKLOADS, strict=True):
                src, dest, config, count = args.args
                self.assertEqual((src, dest), (root / name / "snapshot", root / name / "measurements"))
                self.assertEqual((config["threads"], config["samples"], config["cases"]), (threads, 120, cases))
                self.assertEqual((calls.count(name), count), (repeats, repeats))
            gate.assert_not_called()
            archive.assert_not_called()

    def test_workloads_are_registered(self):
        suites = catalog()["suite"]
        for suite, threads, repeats, cases in release.WORKLOADS:
            self.assertIn(suite, suites)
            self.assertGreaterEqual(repeats, 7)
            if cases:
                self.assertLessEqual(set(cases.split(",")), set(suites[suite]["cases"]))

    def test_failed_suite_never_archives_a_partial_release(self):
        version = (release.ROOT / "VERSION").read_text().strip()
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "output", side_effect=["", "abc", f"v{version}"]), \
                patch.object(release, "prepare"), patch.object(release, "run_once", side_effect=[None, ValueError("bad run")]), \
                patch.object(release, "open_report", return_value={"report": {"expected_runs": 2, "provenance": {
                    "dirty": False, "revision": "abc", "version": version}}}), \
                patch.object(release, "archive") as archive:
            with self.assertRaisesRegex(ValueError, "bad run"):
                release.record(Path(temp) / "runs")
            archive.assert_not_called()

    def test_untagged_revision_cannot_create_a_release_session(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "output", side_effect=["", "abc", "v0.0.0"]):
            with self.assertRaisesRegex(ValueError, "on the measured commit"):
                release.record(Path(temp) / "runs")
            self.assertFalse((Path(temp) / "runs").exists())
