"""Real event ownership with fixture game, prefix, helper process and observers."""
import fcntl
import hashlib
import json
import os
import select
import signal
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import unittest

binary = Path(sys.argv.pop(1)).resolve()

game_main = """
import mmap, sys
with open(sys.argv[1], 'rb') as f:
    game = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
print('ready', flush=True)
sys.stdin.read()
"""

# Stand in for Wine + the Win32 helper. The control connection is private
# to the test; the actual owner and observers share the production protocol.
helper_main = """
import os, socket, sys
assert sys.argv[1].endswith("/libexec/wfcompanion-debug-output.exe")
assert sys.argv[2:] == ["--announce-ready"]
sock = socket.socket(socket.AF_UNIX)
sock.connect(os.path.join(os.environ["WINEPREFIX"], "test"))
sock.sendall((str(os.getpid()) + "\\n").encode())
while data := sock.recv(8192):
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()
"""


def packet(message, sender=1024):
    return struct.pack("<II", sender, len(message)) + message


class Events(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        prefix = self.root / "pfx"
        prefix.mkdir()
        self.ctl = socket.socket(socket.AF_UNIX)
        self.addCleanup(self.ctl.close)
        self.ctl.bind(str(prefix / "test"))
        self.ctl.listen()
        self.ctl.settimeout(2)
        script = self.root / "wine64"
        script.write_text(f"#!{sys.executable}\n" + helper_main)
        script.chmod(0o700)
        game = self.root / "Warframe.x64.exe"
        game.write_bytes(b"game-image")
        self.game = subprocess.Popen(
            [str(game), "-c", game_main, game], executable=sys.executable, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, env={"WINEPREFIX": str(prefix), "WINELOADER": str(script)})
        self.addCleanup(self.stop, self.game)
        self.assertEqual(self.game.stdout.readline(), b"ready\n")
        self.env = dict(os.environ, XDG_RUNTIME_DIR=str(self.root), WFCOMPANION_DEBUG_BRIDGE="")
        self.start = {}
        key = hashlib.sha256(bytes(prefix.resolve())).hexdigest()[:16]
        self.endpoint = self.root / "retinue/games/warframe" / f"dbwin-{key}.sock"

    @staticmethod
    def stop(proc):
        if proc.poll() is None:
            proc.kill()
        proc.communicate(timeout=2)

    def watch(self, *options):
        proc = subprocess.Popen(
            [binary, "warframe", "events", "watch", "--pid", str(self.game.pid), *options],
            env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(self.stop, proc)
        return proc

    def pending_owner(self, *options):
        proc = self.watch(*options)
        sock, _ = self.ctl.accept()
        self.addCleanup(sock.close)
        sock.settimeout(2)
        self.helper = int(sock.recv(32))
        self.assertEqual(0o600, self.endpoint.stat().st_mode & 0o777)
        return proc, sock

    def owner(self, *options):
        proc, sock = self.pending_owner(*options)
        sock.sendall(b"DBW1")
        self.assertTrue(select.select([proc.stdout], [], [], 2)[0])
        self.start[proc] = proc.stdout.readline()
        self.assertTrue(self.start[proc])
        return proc, sock

    def finish(self, proc, expected=0):
        data, err = proc.communicate(timeout=3)
        self.assertEqual(proc.returncode, expected, err)
        rows = [json.loads(line) for line in (self.start.pop(proc, b"") + data).splitlines()]
        self.assertEqual(rows[0]["record"], "start")
        self.assertEqual(rows[0]["data"]["pid"], self.game.pid)
        self.assertEqual(rows[-1]["record"], "summary")
        self.assertTrue(all(row["stream"] == "game.events" for row in rows))
        self.assertEqual(len(rows) - 2, rows[-1]["data"]["records"])
        return [r["data"] for r in rows[1:-1]], rows[-1]["data"]

    def test_fanout_reaping_and_restart(self):
        proc, stream = self.owner("--limit", "5")
        client = socket.socket(socket.AF_UNIX)
        self.addCleanup(client.close)
        client.settimeout(2)
        client.connect(str(self.endpoint))
        data = (packet(b"Got rewards") + packet(b"ThemedProjectionManager.lua: LoadingCompleteEnd")
                + packet(b"InitMapping for all devices with bindings") + packet(b"UIConsoleTrigger::Open()")
                + packet(b"other \xff\x00test"))
        stream.sendall(data[:4])
        stream.sendall(data[4:])
        with client.makefile("rb") as feed:
            self.assertEqual(feed.read(len(data)), data)
        events, summary = self.finish(proc)
        self.assertEqual([line.get("event") for line in events],
                         ["relic_rewards", "relic_suggestions", "close_relic_suggestions", "ui_console_open", None])
        self.assertEqual(events[-1]["message"], "other \ufffd\x00test")
        self.assertEqual(events[0]["windows_pid"], 1024)
        self.assertEqual(summary["queue"]["dropped_items"], 0)
        self.assertFalse(self.endpoint.exists())
        self.assertFalse(Path(f"/proc/{self.helper}").exists())
        proc, _ = self.owner("--seconds", "0.2")
        self.assertEqual(self.finish(proc)[0], [])
        self.assertFalse(Path(f"/proc/{self.helper}").exists())

    def test_existing_owner_no_helper(self):
        self.endpoint.parent.mkdir(parents=True, mode=0o700)
        for path in (self.root / "retinue", self.root / "retinue/games"):
            path.chmod(0o700)
        with self.endpoint.with_suffix(".lock").open("w") as lock, socket.socket(socket.AF_UNIX) as owner:
            fcntl.flock(lock, fcntl.LOCK_EX)
            owner.bind(str(self.endpoint))
            owner.listen()
            owner.settimeout(2)
            self.env["WFCOMPANION_DEBUG_BRIDGE"] = str(self.root / "absent")
            watcher = self.watch("--limit", "2")
            with owner.accept()[0] as stream:
                stream.sendall(packet(b"", 15) + packet(b"x" * 4092))
                events, _ = self.finish(watcher)
                self.assertEqual(events[0]["windows_pid"], 15)
                self.assertEqual(events[1]["message"], "x" * 4092)
                self.assertEqual(stream.recv(1), b"")
            self.assertTrue(self.endpoint.exists())

    def test_protocol_failures_are_terminal(self):
        for data, reason in [(packet(b"complete")[:-2], "truncated"), (struct.pack("<II", 18, 4093), "oversized")]:
            proc, stream = self.owner()
            stream.sendall(packet(b"ok") + data)
            stream.shutdown(socket.SHUT_WR)
            events, summary = self.finish(proc, 1)
            self.assertEqual(events[0]["message"], "ok")
            self.assertIn(reason, summary["stopped"])

    def test_waits_for_listener_without_forwarding_handshake(self):
        proc, stream = self.pending_owner("--limit", "1")
        stream.sendall(b"DB")
        self.assertFalse(select.select([proc.stdout], [], [], 0.05)[0])
        stream.sendall(b"W1" + packet(b"first"))
        self.assertEqual(self.finish(proc)[0][0]["message"], "first")

    def test_failed_start_does_not_claim_an_observation(self):
        proc, stream = self.pending_owner()
        stream.sendall(b"bad!")
        out, err = proc.communicate(timeout=2)
        self.assertEqual(proc.returncode, 1)
        self.assertFalse(out)
        self.assertIn(b"handshake", err)

    def test_idle_exit(self):
        proc, _ = self.owner()
        self.stop(self.game)
        self.assertIn("exited", self.finish(proc, 1)[1]["stopped"])
        self.assertFalse(Path(f"/proc/{self.helper}").exists())

    def test_interrupt_releases_idle_owner(self):
        proc, _ = self.owner()
        proc.send_signal(signal.SIGINT)
        self.assertEqual(self.finish(proc, 130)[0], [])
        self.assertFalse(self.endpoint.exists())
        self.assertFalse(Path(f"/proc/{self.helper}").exists())

    def test_stalled_clients_do_not_hold_the_game(self):
        proc, stream = self.owner()
        client = socket.socket(socket.AF_UNIX)
        self.addCleanup(client.close)
        client.connect(str(self.endpoint))
        # Neither the socket client nor Inspect's stdout drains until EOF.
        stream.sendall(packet(b"a" * 4000) * 900 + packet(b"last"))
        stream.shutdown(socket.SHUT_WR)
        events, summary = self.finish(proc, 1)
        self.assertEqual(events[-1]["message"], "last")
        stats = summary["queue"]
        self.assertLessEqual(stats["peak_items"], 256)
        self.assertLessEqual(stats["peak_bytes"], 1024 * 1024)
        self.assertGreater(stats["dropped_items"], 0)
        self.assertEqual(stats["dropped_items"] + len(events), 901)

    def test_reject_symlink_and_nonprivate_directory(self):
        target = self.root / "target"
        target.mkdir()
        local = self.root / "retinue"
        local.symlink_to(target)
        out, err = self.watch().communicate(timeout=2)
        self.assertFalse(out)
        self.assertIn(b"private", err)
        self.assertFalse(list(target.iterdir()))
        local.unlink()
        local.mkdir()
        local.chmod(0o755)
        out, err = self.watch().communicate(timeout=2)
        self.assertFalse(out)
        self.assertIn(b"private", err)

    def test_bounds(self):
        for option in (("--limit", "0"), ("--seconds", "nan"), ("--limit", "10001")):
            proc = self.watch(*option)
            self.assertEqual(proc.communicate(timeout=2)[0], b"")
            self.assertEqual(proc.returncode, 2)


unittest.main()
