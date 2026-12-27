from pathlib import Path
import runpy
import tempfile
import unittest


bump = runpy.run_path(str(Path(__file__).resolve().parents[1] / "bump-version.py"))["bump"]


class ReleaseVersionTests(unittest.TestCase):
    def test_invalid_versions_preserve_the_shared_version(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bump(root, "1.1.0")
            for invalid in ("01.2.3", "1.1", "1.2.3-rc", "1.2.3.4", ""):
                with self.subTest(version=invalid), self.assertRaises(ValueError):
                    bump(root, invalid)
            self.assertEqual((root / "VERSION").read_text(), "1.1.0\n")
