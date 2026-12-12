import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import release
from run import catalog


class ReleaseTests(unittest.TestCase):
    def test_local_matrix_runs_release_settings_without_tag_or_archive(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "release_identity") as gate, \
                patch.object(release.subprocess, "run") as run, patch.object(release, "archive") as archive:
            root = Path(temp) / "out"
            release.record(root, local=True)
            self.assertEqual([c.args[0][2:] for c in run.call_args_list], [
                ["record", suite, "--threads", str(threads), "--repeats", str(repeats), "--samples", "120",
                 "--cases", cases, "--output", str(root / suite)]
                for suite, threads, repeats, cases in release.WORKLOADS])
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
                patch.object(release.subprocess, "run", side_effect=[None, subprocess.CalledProcessError(1, "bench")]), \
                patch.object(release, "read_json", return_value={"provenance": {
                    "dirty": False, "revision": "abc", "version": version}}), \
                patch.object(release, "archive") as archive:
            with self.assertRaises(subprocess.CalledProcessError):
                release.record(Path(temp) / "runs")
            archive.assert_not_called()

    def test_untagged_revision_cannot_create_a_release_session(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "output", side_effect=["", "abc", "v0.0.0"]):
            with self.assertRaisesRegex(ValueError, "on the measured commit"):
                release.record(Path(temp) / "runs")
            self.assertFalse((Path(temp) / "runs").exists())
