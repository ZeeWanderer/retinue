"""Exercise launch and replacement with private executables, never a game."""
import contextlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest


def until(predicate, timeout=6):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if value := predicate():
            return value
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for {predicate}")


def game(root):
    with (root / "started").open("a") as stream:
        print(os.getpid(), file=stream)
    until((root / "release").exists, 15)
    (root / "released").touch()
    sys.exit(7)


if sys.argv[1] == "--child":
    game(Path(sys.argv[2]))

binary = Path(sys.argv.pop(1)).resolve()


class Launch(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.env = {**os.environ, "HOME": directory.name}
        for var in ("ARCCOMPANION_HANDOFF", "ARCCOMPANION_DEV_RELOAD"):
            self.env.pop(var, None)
        self.exe = self.root / binary.name
        self.stage()

    def stage(self, script=None):
        new = self.root / "staged"
        if script is None:
            shutil.copy(binary, new)
        else:
            new.write_text("#!/bin/sh\n" + script + "\n")
            new.chmod(0o755)
        new.replace(self.exe)

    def call(self, *args, data=None, code=0):
        result = subprocess.run([self.exe, *args], env=self.env, input=data,
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, code, result)
        return result.stdout

    def test_arguments(self):
        self.call("launch", code=2)
        self.call("launch", "--", code=2)
        self.call("launch", "echo", "oops", code=2)
        self.call("launch", "--", self.root / "missing", code=1)
        args = [b"", b"--", b"*\xff", b"with spaces", b"--flag"]
        self.assertEqual(self.call("launch", "--", "printf", r"%s\0", *args),
                         b"".join(x + b"\0" for x in args))
        self.call("launch", "--", "sh", "-c", "kill -TERM $$", code=143)
        self.env["ARCCOMPANION_DEV_RELOAD"] = "bad"
        self.call("launch", "--", "true", code=1)
        self.env["ARCCOMPANION_HANDOFF"] = "1"
        self.call("status", code=1)

    def test_discovery(self):
        self.assertIn(b"ARCCOMPANION_DEV_RELOAD=0", self.call("--help"))
        self.assertNotIn(b"--reload-check", self.call("--help"))
        self.assertIn(b"arccompanion ", self.call("--version"))
        self.assertEqual(self.call("paths"), b"")
        self.assertEqual(json.loads(self.call("paths", "--json")),
                         {"app": "arccompanion", "paths": []})

        def status():
            return json.loads(self.call("status", "--json"))

        self.assertTrue(status()["discovery_error"])
        apps = self.root / ".local/share/Steam/steamapps"
        apps.mkdir(parents=True)
        absent = {"game": "arc", "steam_app_id": 1808500, "observation": "not_implemented",
                  "install_directory": None, "discovery_error": None}
        self.assertEqual(status(), absent)
        other = self.root / 'Extra "Drive"'
        (other / "steamapps").mkdir(parents=True)
        folders = apps / "libraryfolders.vdf"
        folders.write_text('"libraryfolders" {\n// Second library\n"1" { "path" ' +
                           json.dumps(str(other)) + ' "apps" { "1808500" "12345" } } }')
        manifest = other / "steamapps/appmanifest_1808500.acf"
        manifest.write_text('"AppState" { "appid" "1808500" "installdir" "ARC Raiders" }')
        directory = other / "steamapps/common/ARC Raiders"
        self.assertEqual(status(), {**absent, "install_directory": str(directory)})
        self.assertIn(bytes(directory), self.call("status"))
        manifest.write_text('"AppState" { "installdir" "../outside" }')
        self.assertTrue(status()["discovery_error"])
        folders.write_text('"libraryfolders" {')
        self.assertTrue(status()["discovery_error"])

    def test_probe_contract(self):
        request = dict(schema=1, owner=os.getpid(), installed=str(binary), child=None, state={})
        for fields in [{}, {"schema": 0}, {"owner": 1}, {"installed": "relative"},
                       {"state": {"unsupported": True}}, {"child": {"pid": os.getpid(), "started": 1}}]:
            result = self.call("--reload-check", data=json.dumps(request | fields).encode(),
                               code=int(bool(fields)))
            self.assertEqual(result, b"" if fields else b"arccompanion-reload/1\n")

    @contextlib.contextmanager
    def running(self):
        self.log = self.root / "stderr"
        started = self.root / "started"
        with self.log.open("w") as stream:
            proc = subprocess.Popen([self.exe, "launch", "--", sys.executable, __file__,
                                     "--child", self.root], stderr=stream, env=self.env)
        try:
            pid = until(lambda: started.exists() and started.read_text().strip())
            self.game = Path("/proc") / pid
            yield proc
            self.assertEqual(started.read_text().splitlines(), [pid])
        finally:
            (self.root / "release").touch()
            if proc.poll() is None:
                proc.wait(timeout=3)
            until((self.root / "released").exists, 2)

    def check_child(self, proc):
        self.assertIsNone(proc.poll(), self.log.read_text())
        self.assertEqual((self.game / "stat").read_text().split()[3], str(proc.pid))

    def wait_log(self, event, count=1):
        try:
            until(lambda: self.log.read_text().count("reload." + event) >= count)
        except AssertionError:
            self.fail(f"{event} not recorded: {self.log.read_text()}")

    def test_rejection_and_repeated_replacement(self):
        with self.running() as proc:
            live = Path("/proc") / str(proc.pid)
            original = (live / "exe").stat().st_ino
            self.stage("printf 'unrelated/1\\n'")
            self.wait_log("failed")
            self.check_child(proc)
            self.assertEqual((live / "exe").stat().st_ino, original)
            for n in (1, 2):
                self.stage()
                self.wait_log("resumed", n)
                self.assertTrue((live / "exe").samefile(self.exe))
                for fd in (live / "fd").iterdir():
                    self.assertNotIn("memfd:", os.readlink(fd))
                self.check_child(proc)
            self.assertEqual(self.log.read_text().count("reload.failed"), 1)
            (self.root / "release").touch()
            self.assertEqual(proc.wait(timeout=2), 7)

    def test_disabled(self):
        self.env["ARCCOMPANION_DEV_RELOAD"] = "0"
        with self.running() as proc:
            self.stage()
            self.check_child(proc)
            proc.send_signal(signal.SIGINT)
            self.assertEqual(proc.wait(timeout=2), 130)
            self.assertNotIn("reload.", self.log.read_text())
            self.assertNotEqual((self.game / "stat").read_text().split()[2], "Z")

    def slow_candidate(self):
        name = self.root / "probe"
        self.stage('echo $$ > "$HOME/probe"\nexec sleep 60')
        return Path("/proc") / until(lambda: name.exists() and name.read_text().strip())

    def test_signal_while_validating(self):
        with self.running() as proc:
            probe = self.slow_candidate()
            proc.terminate()
            self.assertEqual(proc.wait(timeout=2), 143)
            self.assertFalse(probe.exists())
            self.assertNotEqual((self.game / "stat").read_text().split()[2], "Z")

    def test_child_exit_while_validating(self):
        with self.running() as proc:
            probe = self.slow_candidate()
            (self.root / "release").touch()
            self.assertEqual(proc.wait(timeout=2), 7)
            self.assertFalse(probe.exists())


unittest.main()
