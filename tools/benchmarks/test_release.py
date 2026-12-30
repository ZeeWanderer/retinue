import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import release
import snapshots


class ReleaseTests(unittest.TestCase):
    @staticmethod
    def job(root, directory, config, repeats):
        return {"directory": directory, "report": {"suite": root.name, "config": config,
                "expected_runs": repeats}}

    def test_local_matrix_is_never_published(self):
        with tempfile.TemporaryDirectory() as temp, patch("release.release_identity") as gate, \
                patch("release.prepare") as prepare, patch("release.open_report", side_effect=self.job) as opened, \
                patch("release.run_once") as run, patch("release.finish_report") as finish, \
                patch("release.archive") as archive:
            dest = Path(temp) / "session"
            release.record(dest, local=True)
            suites = list(snapshots.catalog()["suite"])
            prepare.assert_called_once_with({s: dest / s for s in suites}, identity=None)
            self.assertEqual(finish.call_count, len(suites))
            self.assertEqual(run.call_count, 8 * len(suites))
            order = [call.args[0]["report"]["suite"] for call in run.call_args_list]
            self.assertEqual(order[:2 * len(suites)], suites + suites[1:] + suites[:1])
            for call in opened.call_args_list:
                src, output, config, rounds = call.args
                self.assertEqual(output, src / "measurements")
                self.assertEqual((config["samples"], rounds), (180, 8))
            gate.assert_not_called()
            archive.assert_not_called()

    def test_dirty_or_untagged_checkout_cannot_start_publication(self):
        for outputs in ([" M changed"], ["", "abc", "v0.0.0"]):
            with tempfile.TemporaryDirectory() as temp, patch("snapshots.output", side_effect=outputs):
                with self.assertRaises(ValueError):
                    release.record(Path(temp) / "runs")
                self.assertFalse((Path(temp) / "runs").exists())

    def test_build_cannot_be_published_if_source_changes(self):
        with tempfile.TemporaryDirectory() as temp, patch("snapshots.checkpoint_identity", return_value={"revision": "b"}), \
                patch("snapshots.subprocess.run") as build, patch("snapshots.freeze"):
            root = Path(temp) / "snapshot"
            with self.assertRaisesRegex(ValueError, "during preparation"):
                snapshots.prepare({snapshots.SUITE: root}, identity={"revision": "a"})
            self.assertIn("--isolated", build.call_args.args[0])
            self.assertFalse(root.exists())

    def test_checkpoint_needs_a_clean_commit_and_never_claims_a_version(self):
        with patch("snapshots.output", side_effect=[" M changed"]):
            with self.assertRaisesRegex(ValueError, "clean checkout"):
                snapshots.checkpoint_identity()
        with patch("snapshots.output", side_effect=["", "abc"]):
            identity = snapshots.checkpoint_identity()
        self.assertEqual(identity, {"revision": "abc", "dirty": False})
        with tempfile.TemporaryDirectory() as temp, patch("release.prepare") as prepare, \
                patch("release.checkpoint_identity", side_effect=[identity, identity]), \
                patch("release.measure", return_value=["report"]), \
                patch("release.read_json", return_value={"provenance": identity}), patch("release.archive") as archive:
            release.record(Path(temp) / "runs", checkpoint=True)
            self.assertEqual(prepare.call_args.kwargs["identity"], identity)
            archive.assert_called_once()

    def test_only_complete_measurements_of_the_tag_are_archived(self):
        identity = {"revision": "a", "version": "1", "dirty": False}
        moved = {**identity, "revision": "b"}
        for source, first in [(identity, identity), (moved, identity), (identity, moved)]:
            with tempfile.TemporaryDirectory() as temp, patch("release.prepare"), \
                    patch("release.release_identity", side_effect=[identity, source]), \
                    patch("release.open_report", side_effect=self.job), patch("release.run_once"), \
                    patch("release.finish_report"), patch("release.archive") as archive:
                dest = Path(temp) / "runs"
                reports = [{"provenance": identity} for _ in snapshots.catalog()["suite"]]
                reports[0] = {"provenance": first}
                with patch("release.read_json", side_effect=reports):
                    if source == first == identity:
                        release.record(dest)
                        self.assertEqual(archive.call_count, len(reports))
                    else:
                        with self.assertRaisesRegex(ValueError, "during measurement"):
                            release.record(dest)
                        archive.assert_not_called()

    def test_aborted_measurement_leaves_history_untouched(self):
        with tempfile.TemporaryDirectory() as temp, patch("release.prepare"), \
                patch("release.release_identity", return_value={"revision": "a"}), \
                patch("release.open_report", side_effect=self.job), \
                patch("release.run_once", side_effect=ValueError("interrupted")), patch("release.archive") as archive:
            with self.assertRaisesRegex(ValueError, "interrupted"):
                release.record(Path(temp) / "runs")
            archive.assert_not_called()


if __name__ == "__main__":
    unittest.main()
