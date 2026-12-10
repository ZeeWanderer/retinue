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
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "output", side_effect=["", "abc"]), \
                patch.object(release.subprocess, "run", side_effect=[None, subprocess.CalledProcessError(1, "bench")]), \
                patch.object(release, "read_json", return_value={"provenance": {
                    "dirty": False, "revision": "abc", "version": (release.ROOT / "VERSION").read_text().strip()}}), \
                patch.object(release, "archive") as archive:
            with self.assertRaises(subprocess.CalledProcessError):
                release.record(Path(temp) / "runs")
            archive.assert_not_called()
