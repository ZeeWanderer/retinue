import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import tomllib
import unittest
from unittest.mock import patch


bump = runpy.run_path(str(Path(__file__).resolve().parents[1] / "bump-version.py"))["bump"]


class ReleaseVersionTests(unittest.TestCase):
    def test_bump_updates_inherited_version_and_lock_or_restores_all_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "member/src").mkdir(parents=True)
            (root / "member/src/lib.rs").touch()
            (root / "member/Cargo.toml").write_text(
                '[package]\nname = "member"\nversion.workspace = true\nedition = "2024"\n')
            (root / "Cargo.toml").write_text(
                '[workspace]\nmembers = ["member"]\nresolver = "3"\n[workspace.package]\nversion = "1.0.0"\n')
            (root / "VERSION").write_text("1.0.0\n")
            subprocess.run(["cargo", "generate-lockfile", "--offline"], cwd=root, check=True)
            bump(root, "1.1.0")
            self.assertEqual((root / "VERSION").read_text(), "1.1.0\n")
            self.assertEqual(tomllib.loads((root / "Cargo.lock").read_text())["package"][0]["version"], "1.1.0")
            files = [root / p for p in ("Cargo.toml", "VERSION", "Cargo.lock")]
            before = [p.read_bytes() for p in files]
            with patch.dict(os.environ, CARGO="false"), self.assertRaises(subprocess.CalledProcessError):
                bump(root, "2.0.0")
            with self.assertRaises(ValueError):
                bump(root, "01.2.3")
            self.assertEqual([p.read_bytes() for p in files], before)
