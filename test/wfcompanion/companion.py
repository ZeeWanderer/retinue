"""C++ Warframe collector through a real socket with a controlled game."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import unittest

import gep


def parent(binary, game, action):
    control = os.dup(0)
    mode = "stock" if action == "stock" else "inventory"
    fixture = subprocess.Popen([game, "-B", gep.__file__, "child", game, "0", mode, str(control)],
                               executable=sys.executable, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               pass_fds=(control,))
    assert fixture.stdout.readline() == b"ready\n"
    os.set_inheritable(fixture.stdin.fileno(), True)
    args = [binary, "--pid", str(fixture.pid)]
    if action == "probe":
        args.insert(1, "probe")
    os.execv(binary, args)


if len(sys.argv) == 1 and os.environ.get("WFCOMPANION_DEBUG_BRIDGE") == __file__:
    (Path(os.environ["WINEPREFIX"])/"helper.pid").write_text(str(os.getpid()))
    while (Path(os.environ["WINEPREFIX"])/"hold-events").exists():
        time.sleep(.02)
    record = b"ThemedProjectionManager.lua: LoadingCompleteEnd private-contents"
    sys.stdout.buffer.write(struct.pack("<II", 123, len(record)) + record)
    sys.stdout.buffer.flush()
    marker = Path(os.environ["WINEPREFIX"]) / "reward"
    while not marker.exists():
        time.sleep(.02)
    record = b"Got rewards"
    sys.stdout.buffer.write(struct.pack("<II", 123, len(record)) + record)
    sys.stdout.buffer.flush()
    time.sleep(30)
    sys.exit()

if sys.argv[1] == "parent":
    parent(*sys.argv[2:])

binary = Path(sys.argv.pop(1))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"daemon"))
import notifications as n

root = Path(__file__).resolve().parents[2]


class Companion(n.Harness, unittest.TestCase):
    def start(self):
        # A private daemon uses its own directory as the state root.
        state = self.root / "retinue"
        self.path = str(state / "service-v1.sock")
        self.db = state / "state.db"
        env = os.environ.copy()
        env.pop("WFCOMPANION_LOG", None)
        self.server = n.start_daemon(state, env=env)

    def setUp(self):
        super().setUp()
        self.exe = self.root / "wfcompanion"
        self.install()
        self.game = self.root / "Warframe.x64.exe"
        self.game.write_bytes(gep.executable(0))
        runtime = self.root / "run"
        runtime.mkdir(mode=0o700)
        self.env = dict(os.environ, RETINUE_SERVICE_SOCKET=self.path, WFCOMPANION_DEV_RELOAD="1",
                        HOME=str(self.root), XDG_STATE_HOME=str(self.root), WFCOMPANION_LOG=str(self.root/"log"),
                        XDG_RUNTIME_DIR=str(runtime), XDG_DATA_HOME=str(self.root),
                        WFCOMPANION_CAPTURE_DIR=str(self.root/"images"),
                        WFCOMPANION_RELIC_SCREENSHOT=str(root / "assets/warframe/overlay/platinum.png"))
        self.env.pop("WFCOMPANION_RELOAD_FD", None)
        self.env.update(WINEPREFIX=str(self.root), WINELOADER=sys.executable,
                        WFCOMPANION_DEBUG_BRIDGE=str(Path(__file__).resolve()))
        self.build = hashlib.sha256(self.game.read_bytes()).hexdigest()
        self.command = [sys.executable, "-B", __file__, "parent", self.exe, self.game]
        self.journal = self.root / "retinue/games/warframe/companion.log"

    def install(self):
        tmp = self.root/"stage"
        shutil.copy(binary,tmp)
        tmp.replace(self.exe)

    def test_reports(self):
        def run(*cmd):
            return subprocess.check_output(cmd, env=self.env, timeout=4, stdin=subprocess.DEVNULL)
        paths = json.loads(run(self.exe, "paths"))
        self.assertEqual(paths["app"], "wfcompanion")
        self.assertEqual([x["path"] for x in paths["paths"]],
                         [str(self.root/p) for p in ["images", "retinue/games/warframe", "retinue",
                                                    "run/retinue/games/warframe", "applications", "."]])
        (self.root/"log").write_text("".join(f"{i}\n" for i in range(150)))
        lines = run(self.exe, "logs").splitlines()
        self.assertEqual(len(lines), 101)
        self.assertEqual(lines[1], b"50")
        state = json.loads(run(*self.command, "probe"))
        self.assertEqual(state["phase"], "game")
        self.assertTrue(state["running"])
        self.assertGreater(state["pid"], 0)
        for args in [("probe", "--pid", "-1"), ("launch", "--"), ("--pid", "0")]:
            result = subprocess.run([self.exe, *args], env=self.env, capture_output=True, timeout=2)
            self.assertEqual(result.returncode, 2)

    @contextlib.contextmanager
    def observing(self):
        with subprocess.Popen([*self.command, "observe"], env=self.env, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as source:
            try:
                yield source
            finally:
                source.terminate()
                out, self.err = source.communicate(timeout=5)
                self.assertNotIn(b"LastInventorySync", out+self.err)
                self.assertNotIn(b"private-contents", out+self.err)

    def cli(self, *args):
        return json.loads(subprocess.check_output(
            [n.client, "--socket", self.path, "--json", "warframe", *args], timeout=4))

    def wait_for(self, condition):
        until = time.monotonic()+7
        while time.monotonic() < until:
            state = self.cli("status")
            if condition(state):
                return state
            time.sleep(.05)
        self.fail(f"No matching status: {state}")

    def live(self):
        def ready(state):
            checks = {row["name"]: row["passed"] for row in state.get("checks", [])}
            return state["connected"] and checks.get("game_events") and checks.get("http_inventory")
        state = self.wait_for(ready)
        self.assertEqual(state["build"], (root / "VERSION").read_text().strip())
        until = time.monotonic()+3
        while self.build not in self.query("read_rotation {}"):
            self.assertLess(time.monotonic(), until)
        checks = {row["name"]: row["passed"] for row in state["checks"]}
        self.assertIsNone(checks["relic_selection"])
        return state

    @unittest.skipUnless(shutil.which("tesseract"), "needs the optional OCR tool")
    def test_selection_recognition_does_not_pass_the_native_reader(self):
        self.env["WFCOMPANION_RELIC_SCREENSHOT"] = str(
            root / "test/wfcompanion/fixtures/relic_selection_lith_2560x1440.jpg")
        with self.observing():
            self.live()
            state = self.wait_for(lambda status: any(
                c["name"] == "relic_selection_ocr" and c["passed"] is not None
                for c in status.get("checks", [])))
            checks = {row["name"]: row["passed"] for row in state["checks"]}
            self.assertTrue(checks["relic_selection_ocr"], state["checks"])
            self.assertIsNone(checks["relic_selection"])
            self.assertIsNone(checks["relic_rewards_ocr"])

    def test_transitional_capture_gets_one_retry(self):
        self.env["WFCOMPANION_RELIC_SCREENSHOT"] = str(
            root / "test/wfcompanion/fixtures/relic_selection_lith_2560x1440.jpg")
        tool = self.root / "delayed-recognition"
        tool.write_text(f"""#!{sys.executable}
import os
from pathlib import Path
attempts = Path(os.environ["WINEPREFIX"]) / "attempts"
with attempts.open("a") as out:
    out.write("x")
if attempts.read_text() == "xx":
    print("LITH")
""")
        tool.chmod(0o700)
        self.env["WFCOMPANION_TESSERACT"] = str(tool)
        with self.observing():
            self.live()
            state = self.wait_for(lambda status: any(
                c["name"] == "relic_selection_ocr" and c["passed"] is not None
                for c in status.get("checks", [])))
            checks = {row["name"]: row["passed"] for row in state["checks"]}
            self.assertTrue(checks["relic_selection_ocr"], state["checks"])
            self.assertIsNone(checks["relic_selection"])
            self.assertEqual((self.root / "attempts").read_text(), "xx")

    def test_commands_and_reward_capture(self):
        with self.observing():
            self.live()
            self.assertTrue(self.cli("hud", "show")["applied"])
            self.assertTrue(self.cli("status")["hud"])
            self.assertTrue(self.cli("overlay", "hide")["applied"])
            self.assertFalse(self.cli("status")["overlay"])
            dest = self.root/"captures"/"test"
            arm = ("capture-rewards", dest, "--timeout", "30")
            self.assertTrue(self.cli(*arm)["applied"])
            armed = self.cli("status")["capture"]
            self.assertEqual(armed["state"], "armed")
            self.assertEqual(armed["expires_ms"], int(armed["job"].split("-")[1]) + 30_000)
            self.assertTrue(self.cli("capture-rewards", "--cancel")["applied"])
            self.assertEqual(self.cli("status")["capture"]["state"], "cancelled")
            self.assertFalse(dest.exists())
            self.assertTrue(self.cli(*arm)["applied"])
            job = self.cli("status")["capture"]["job"]
            (self.root/"reward").touch()
            result = self.wait_for(lambda s: s.get("capture", {}).get("state") == "partial")["capture"]
            self.assertEqual(result["job"], job)
            self.assertGreater(result["written_bytes"], 0)
            self.assertEqual(dest.stat().st_mode & 0o777, 0o700)
            meta = json.loads((dest/"metadata.json").read_text())
            self.assertEqual(meta["job"], job)
            self.assertGreaterEqual(meta["trigger_to_capture_ms"], 650)
            self.assertEqual(meta["image"]["status"], "captured")
            self.assertEqual(meta["ui_capture"]["status"], "failed")
            self.assertEqual((dest/"relic-reward.png").stat().st_mode & 0o777, 0o600)

    def test_updates_reconnect_and_sealed_replacement(self):
        log = self.root / "log"
        log.write_bytes(b"." * (1 << 20))
        self.journal.parent.mkdir(parents=True, exist_ok=True)
        previous = b'{"event":"previous","message":"retained"}\n'
        self.journal.write_bytes(previous.rjust(1 << 20, b"\n"))
        gate = self.root/"hold-events"
        gate.touch()
        with self.observing() as source:
            helper = self.root/"helper.pid"
            state = self.wait_for(lambda s: helper.exists() and any(
                c["name"] == "http_inventory" and c["passed"] for c in s.get("checks", [])))
            checks = {row["name"]: row["passed"] for row in state["checks"]}
            self.assertIsNone(checks["game_events"])
            gate.unlink()
            first = self.live()
            source.stdin.write(b"x")
            source.stdin.flush()
            self.assertTrue(self.cli("hud", "show")["applied"])
            self.assertTrue(self.cli("overlay", "hide")["applied"])
            self.stop()
            self.start()
            self.assertTrue(self.live()["hud"])
            old = int(helper.read_text())
            self.install()
            self.wait_for(lambda s: helper.read_text().strip() not in ("", str(old)))
            with self.assertRaises(ProcessLookupError):
                os.kill(old, 0)
            restored = self.live()
            self.assertEqual(restored["pid"], first["pid"])
            self.assertTrue(restored["hud"])
            self.assertFalse(restored["overlay"])
        self.assertIn(b"reload.resumed", self.err)
        self.assertEqual((self.root / "log.1").stat().st_size, 1 << 20)
        self.assertEqual(log.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.journal.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.journal.read_bytes(), log.read_bytes())
        rows = self.cli("query", "logs", "application=companion", "--fields", "event,path", "--limit", "500")["rows"]
        self.assertIn({"event": "previous", "path": str(self.journal) + ".1"}, rows)
        self.assertEqual([r["path"] for r in rows if r["event"] == "reload.resumed"], [str(self.journal)])
        self.assertNotIn(b"LastInventorySync", log.read_bytes())
        self.assertNotIn(b"private-contents", log.read_bytes())
        self.stop()
        lines = subprocess.check_output([self.exe, "logs"], env=self.env, timeout=4).splitlines()
        self.assertEqual(Path(os.fsdecode(lines[0])), log)
        rows = [json.loads(line) for line in lines[1:]]
        events = [row["event"] for row in rows]
        self.assertIn("reload.exec", events)
        self.assertIn("reload.resumed", events)
        self.assertEqual(events[-1], "session.stop")
        self.assertIn("ok", [row["message"] for row in rows if row["event"] == "game_events"])

    def test_unsafe_log_override_does_not_disable_retained_events(self):
        private = self.root / "unrelated"
        private.write_text("not a companion event\n")
        (self.root / "log").symlink_to(private)
        with self.observing():
            self.wait_for(lambda s: s["connected"])
        self.assertEqual(private.read_text(), "not a companion event\n")
        rows = self.cli("query", "logs", "application=companion", "--fields", "event,message")["rows"]
        self.assertNotIn("not a companion event", json.dumps(rows))
        self.assertEqual(sum(row["event"] == "log.unavailable" for row in rows), 1)
        self.assertIn("session.stop", [row["event"] for row in rows])

    def test_log_override_alias_is_written_once(self):
        alias = self.root / "alias"
        alias.symlink_to(self.journal.parent, target_is_directory=True)
        self.env["WFCOMPANION_LOG"] = str(alias / self.journal.name)
        with self.observing():
            self.wait_for(lambda s: s["connected"])
        events = [json.loads(line)["event"] for line in self.journal.read_text().splitlines()]
        self.assertEqual(events.count("session.start"), 1)
        self.assertEqual(events.count("session.stop"), 1)
        self.assertNotIn("log.unavailable", events)


    def test_collector_reads_leave_controls_and_live_session_intact(self):
        with self.observing():
            before = self.live()
            first = self.cli("collectors")
            self.assertEqual(first["jobs"], [])
            self.assertEqual(set(first), {"jobs", "sample"})
            self.assertIn("count", first["sample"]["work"])
            self.assertIn("dropped_items", first["sample"]["queue"])
            next_sample = self.cli("collectors")["sample"]
            self.assertGreater(next_sample["observed_ms"], first["sample"]["observed_ms"])
            self.assertGreaterEqual(next_sample["work"]["count"], first["sample"]["work"]["count"])
            self.assertNotIn("player_sources", next_sample)
            self.assertTrue(self.cli("hud", "show")["applied"])
            after = self.cli("status")
            self.assertEqual(after["pid"], before["pid"])
            self.assertTrue(after["hud"])


if __name__ == "__main__":
    unittest.main(argv=[__file__])
