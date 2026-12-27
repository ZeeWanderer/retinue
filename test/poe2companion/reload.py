"""Check the real PoE2 handoff envelope and launch owner without a game."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest


binary = Path(sys.argv.pop(1)).resolve()


class Reload(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.env = {**os.environ, "HOME": directory.name, "POE2COMPANION_DEV_RELOAD": "1"}
        for name in ("POE2COMPANION_RELOAD_FD", "DISPLAY", "WAYLAND_DISPLAY",
                     "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
            self.env.pop(name, None)
        self.env["XDG_RUNTIME_DIR"] = directory.name

    def test_candidate(self):
        for overlay in (False, True):
            for hud in (False, True):
                request = dict(schema=2, owner=os.getpid(), child=None, installed=str(binary),
                               state=dict(overlay=overlay, hud=hud))
                result = subprocess.run([binary, "--reload-check"], env=self.env,
                                        input=json.dumps(request).encode(),
                                        capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 0, result)
                self.assertEqual(result.stdout, b"poe2companion-reload/2\n")

    def test_replace(self):
        exe = self.root / binary.name
        staged = self.root / "candidate"
        log = self.root / "stderr"

        def wait_for(event):
            deadline = time.monotonic() + 8
            while process.poll() is None and time.monotonic() < deadline:
                if event in log.read_text():
                    return
                time.sleep(0.025)
            self.fail(log.read_text())

        shutil.copy(binary, exe)
        with log.open("w") as out:
            process = subprocess.Popen([exe, "launch", "--", "sh", "-c",
                                        'echo $$ >> "$HOME/started"; read result; exit 7'],
                                       env=self.env, stdin=subprocess.PIPE, stderr=out)
        try:
            wait_for("reload.watching")
            # An unrelated executable fails admission. The next update must still work.
            shutil.copy("/bin/false", staged)
            staged.replace(exe)
            wait_for("reload.failed")
            shutil.copy(binary, staged)
            staged.replace(exe)
            wait_for("reload.resumed")
            self.assertTrue(Path(f"/proc/{process.pid}/exe").samefile(exe))
        finally:
            process.communicate(input=b"done\n", timeout=8)
        self.assertEqual(process.returncode, 7, log.read_text())
        self.assertEqual(len((self.root / "started").read_text().splitlines()), 1)


if __name__ == "__main__":
    unittest.main()
