#!/usr/bin/env python3
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parents[1]


class DataFileHelpersTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def run_helper(self, script, *args):
        return subprocess.run(
            [sys.executable, str(SCRIPTS / script), *args], cwd=self.root,
            capture_output=True, text=True, check=True,
        ).stdout.strip()

    def test_explicit_files(self):
        export = self.root / "ExportTest.json"
        export.write_text('[{"name": "explicit"}]')
        for path in [export.name, str(export)]:
            self.assertEqual(self.run_helper("export_keys.py", path), "explicit")
        directory = self.root / "other"
        directory.mkdir()
        data = directory / "data.json"
        data.write_text('{"test_key": "explicit"}')
        for path in [str(data.relative_to(self.root)), str(data)]:
            self.assertEqual(self.run_helper("lang_lookup.py", "test_key", "--file", path), "explicit")
            self.assertEqual(
                self.run_helper("worldstate_inspect.py", path, "--values", "explicit"),
                "test_key = explicit",
            )

    def test_missing_files_are_errors(self):
        for script, args in [
            ("export_keys.py", ["missing.json"]),
            ("lang_lookup.py", ["test_key", "--file", "missing.json"]),
            ("worldstate_inspect.py", ["missing.json", "--top-keys"]),
        ]:
            with self.subTest(script=script), self.assertRaises(subprocess.CalledProcessError) as error:
                self.run_helper(script, *args)
            self.assertIn("not found", error.exception.stderr)


if __name__ == "__main__":
    unittest.main()
