import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch


tools = runpy.run_path(str(Path(__file__).resolve().parents[1] / "train-pgo.py"))
train = tools["train"]
collect = tools["collect"]


class ReleaseTraining(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()

    def test_isolated_cases_and_holdouts(self):
        holdouts = {"foundry-reflow", "drag-over-grid", "scene-change", "tooltip-toggle",
                    "scale-change", "replacement"}
        original = os.environ.get("LLVM_PROFILE_FILE")

        def replay(command, *, env, **kwargs):
            self.assertEqual(command[1:], ["--case", command[2], "--samples", "96"])
            self.assertNotIn(command[2], holdouts)
            path = Path(env["LLVM_PROFILE_FILE"])
            self.assertEqual(path.parent.parts[-2:], (app, command[2]))
            self.assertEqual(Path(env["HOME"]), path.parent)
            for key in ("CACHE", "CONFIG", "STATE", "DATA"):
                self.assertEqual(Path(env[f"XDG_{key}_HOME"]).parent, path.parent)
            path.with_name("1-123.profraw").touch()

        with patch("subprocess.run", side_effect=replay):
            for app, cases in tools["CASES"].items():
                files = collect(self.root, self.root, app, cases)
                self.assertEqual(len(set(files)), len(cases))
        self.assertEqual(os.environ.get("LLVM_PROFILE_FILE"), original)

    def test_missing_case_cannot_reuse_previous_run(self):
        (self.root / "old.profraw").touch()
        with patch("subprocess.run"), self.assertRaisesRegex(ValueError, "no profile data"):
            collect(self.root, self.root, "wfgui", ["hover"])

    @unittest.skipUnless(shutil.which("llvm-profdata"), "needs llvm-profdata")
    def test_equal_app_weight_with_different_counter_totals(self):
        tool = self.root / "llvm-profdata"
        tool.symlink_to(shutil.which("llvm-profdata"))
        identity = f"{self.root}/clang\nfingerprint\n"
        (self.root / "pgo-training.txt").write_text(identity)
        output = self.root / "trial.profdata"

        def synthetic(build, directory, app, cases):
            count = {"wfgui": 100, "wfcompanion": 10, "poe2companion": 50}[app]
            data = directory / f"{app}.txt"
            data.write_text(f":ir\n{app}_main\n1234\n1\n{count}\nmain\n1445\n1\n12345\n")
            return [data]

        with patch.dict(train.__globals__, RESEARCH=self.root, collect=synthetic):
            train(self.root, output)
        self.assertEqual(Path(f"{output}.identity").read_text(), identity)
        self.assertEqual(tools["total_count"](tool, output), 30000)
        summary = subprocess.check_output([tool, "show", output], text=True)
        self.assertIn("Maximum function count: 10000", summary)
        names = subprocess.check_output([tool, "show", "--all-functions", output], text=True)
        self.assertNotIn("  main:", names)
        for app, count in (("wfgui", 100), ("wfcompanion", 10), ("poe2companion", 50)):
            self.assertIn(f"  {app}_main:", names)
            profile, = self.root.glob(f"trial-*/{app}.profdata")
            self.assertEqual(Path(f"{profile}.identity").read_text(), identity)
            self.assertEqual(tools["total_count"](tool, profile), count)
