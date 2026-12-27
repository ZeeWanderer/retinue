"""Game identity from known child processes and read-only fixture mappings."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from compatibility import image

binary = Path(sys.argv.pop(1)).resolve()

# Give the fixture its own argv[0], as Wine does. Keep its file open even
# across directory changes, so the reader has to verify the actual mapping.
program = """
import mmap
import sys
images = []
for path in sys.argv[1:]:
    with open(path, "rb") as file:
        images.append(mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ))
print("ready", flush=True)
sys.stdin.read()
"""


class Process(unittest.TestCase):
    def setUp(self):
        # In addition to tmpfs, exercise the checkout mount (often a Btrfs
        # subvolume whose stat device differs from the maps device).
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("TEST_GAME_DIR"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def image(self, name):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"fixture" * 700)
        return path

    @contextlib.contextmanager
    def session(self, name, *files):
        env = {"WINEPREFIX": str(self.root / "compat/pfx")}
        with subprocess.Popen([name, "-c", program, *files], executable=sys.executable,
                              env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as child:
            try:
                self.assertEqual(child.stdout.readline(), b"ready\n")
                yield str(child.pid)
            finally:
                child.stdin.close()

    def inspect(self, game, pid, code=0):
        args = ["--pid", pid] if pid else []
        result = subprocess.run([binary, game, "process", *args], capture_output=True, timeout=5)
        self.assertEqual(result.returncode, code, result.stderr)
        if not code:
            return json.loads(result.stdout)
        self.assertFalse(result.stdout)

    def test_warframe_loaded_identity(self):
        path = self.image("game (test)/Warframe.x64.exe")
        with self.session(r"Z:\game\Warframe.x64.exe", path) as pid:
            before = self.inspect("warframe", pid)
            self.assertEqual(before["game"]["pid"], int(pid))
            self.assertEqual(before["game"]["compat_data"], str(self.root / "compat"))
            binary = before["identity"]["executable"]
            self.assertEqual(binary["path"], str(path))
            self.assertEqual(binary["modified_unix_ms"], path.stat().st_mtime_ns // 1000000)
            self.assertEqual(binary["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
            self.inspect("poe2", pid, code=1)
            self.image("other").replace(path)
            self.inspect("warframe", pid, code=1)

    def test_warframe_live_probes(self):
        path = self.image("game/Warframe.x64.exe")
        path.write_bytes(image())
        report = self.root / "metadata.json"
        with self.session(path, path) as pid:
            def run(command,*args):
                return subprocess.run([binary,"warframe",command,"--pid",pid,*args],
                                      capture_output=True,timeout=10)
            data = run("adapter")
            self.assertEqual(data.returncode,0,data.stderr)
            out = json.loads(data.stdout)
            self.assertEqual(out["identity"],self.inspect("warframe",pid)["identity"])
            self.assertEqual(out["adapter"]["status"],"unsupported")
            self.assertEqual(set(out["probes"]),{"inventory","game_metadata","scaleform"})
            for probe in out["probes"].values():
                self.assertEqual(probe["status"],"unavailable")
                self.assertTrue(probe["reason"])
            self.assertEqual(run("adapter","--list").returncode,2)
            self.assertEqual(run("inventory").returncode,1)
            self.assertEqual(run("metadata","--output",report).returncode,1)
            self.assertFalse(report.exists())

    def test_launcher_not_game(self):
        with self.session(r"Z:\Warframe\Tools\Launcher.exe") as pid:
            state = self.inspect("warframe", pid)
            self.assertIsNone(state["identity"])
            self.assertTrue(state["game"]["launcher_running"])
            self.assertFalse(state["game"]["running"])

    def test_poe_identity(self):
        path = self.image("Path of Exile 2/PathOfExileSteam.exe")
        with self.session(path, path) as pid:
            result = self.inspect("poe2", pid)
            self.assertEqual(result["executable"], str(path))
            self.assertEqual(result["pid"], int(pid))
            self.assertGreater(result["started"], 0)
            self.assertGreater(result["image_base"], 0)
        wrong = self.image("Path of Exile/PathOfExileSteam.exe")
        with self.session(path, wrong) as pid:
            self.inspect("poe2", pid, code=1)
        duplicate = self.image("other/Path of Exile 2/PathOfExileSteam.exe")
        with self.session(path, path, duplicate) as pid:
            self.inspect("poe2", pid, code=1)

    def test_reject_non_game(self):
        self.inspect("warframe", str(os.getpid()), code=1)
        self.inspect("poe2", "0", code=2)

    def test_discovery_distinguishes_simultaneous_games(self):
        initial = subprocess.run([binary, "poe2", "process"], capture_output=True, timeout=5)
        if initial.returncode or json.loads(initial.stdout):
            self.skipTest("a real game already owns auto-discovery")
        first = self.image("Path of Exile/PathOfExileSteam.exe")
        second = self.image("Path of Exile 2/PathOfExileSteam.exe")
        with self.session(first, first), self.session(second, second) as pid:
            self.assertEqual(self.inspect("poe2", None)["pid"], int(pid))
            with self.session(second, second):
                self.inspect("poe2", None, code=1)
                self.assertEqual(self.inspect("poe2", pid)["pid"], int(pid))

    def doctor(self, *prefix, **env):
        result = subprocess.run([binary, *prefix, "doctor"], env=dict(os.environ, **env),
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def test_doctor_reports_tool_protocol_independently(self):
        baseline = self.doctor()
        self.assertTrue(baseline["tools"]["luau_decompiler"]["compatible"])
        self.assertEqual(baseline["tools"], self.doctor("warframe")["tools"])
        path = self.root / "helper"
        tools = self.doctor(WFINSPECT_LUAU_DECOMPILER=path, WFINSPECT_OODLE_COMMAND=path)["tools"]
        self.assertFalse(tools["luau_decompiler"]["available"])
        self.assertFalse(tools["oodle_decoder"]["available"])
        path.write_text("""#!/bin/sh
test "$1" = --describe || exit 1
echo '{"version":"test","protocol":2,"tool":"wf-luau-decompiler"}'
""")
        path.chmod(0o700)
        info = self.doctor(WFINSPECT_LUAU_DECOMPILER=path)["tools"]["luau_decompiler"]
        self.assertTrue(info["available"])
        self.assertFalse(info["compatible"])
        self.assertEqual(info["protocol"], 2)
        path.write_text("#!/bin/sh\necho invalid\n")
        info = self.doctor(WFINSPECT_LUAU_DECOMPILER=path)["tools"]["luau_decompiler"]
        self.assertFalse(info["compatible"])
        self.assertIsNone(info["protocol"])

    def test_doctor_does_not_claim_unknown_build_support(self):
        if self.doctor()["game"]["status"] != "stopped":
            self.skipTest("a real game already owns auto-discovery")
        path = self.image("game/Warframe.x64.exe")
        with self.session(path, path) as pid:
            game = self.doctor()["game"]
            self.assertEqual(game["status"], "running")
            self.assertEqual(game["identity"], self.inspect("warframe", pid)["identity"])
            self.assertEqual(game["adapter"]["status"], "not_probed")
            self.image("new").replace(path)
            after = self.doctor()
            self.assertEqual(after["game"]["status"], "error")
            self.assertTrue(after["tools"]["luau_decompiler"]["compatible"])


unittest.main()
