import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import release
from run import catalog


class ReleaseTests(unittest.TestCase):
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
