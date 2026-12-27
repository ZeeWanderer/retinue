#!/usr/bin/env python3
"""Private service handoff, with executable replacement and a failed candidate."""
import contextlib
import json
from pathlib import Path
import shutil
import signal
import socket
import sqlite3
import struct
import subprocess
import sys
import unittest


def wrong_watermark():
    with socket.socket(fileno=3) as gate:
        gate.sendall(struct.pack("=IIQ", 1, 1, 0))
        version, step, mark = struct.unpack("=IIQ", gate.recv(16))
        if (version, step) == (1, 9):  # Managed lifetime before prepare_on_demand.
            version, step, mark = struct.unpack("=IIQ", gate.recv(16))
            assert (version, step) == (1, 8)
        else:
            assert (version, step) == (1, 2)
        gate.sendall(struct.pack("=IIQ", 1, 3, mark + 1))
        assert struct.unpack("=IIQ", gate.recv(16))[1] == 7


if __name__ == "__main__" and sys.argv[1] == "--generation":
    wrong_watermark()
    sys.exit(0)

import notifications as n


class Replacement(n.Harness, unittest.TestCase):
    def install(self, source):
        staged = self.root / "staged"
        shutil.copyfile(source, staged)
        staged.chmod(0o700)
        staged.replace(self.binary)

    def start(self):
        self.binary = self.root / "daemon"
        self.install(n.daemon)
        self.server = n.start_daemon(self.root, binary=self.binary)
        self.listener = Path(self.path).stat().st_ino

    def reload(self, expected):
        self.server.send_signal(signal.SIGHUP)
        self.assertEqual(n.line(self.server.stdout), expected)
        self.assertEqual(Path(self.path).stat().st_ino, self.listener)

    def test_explicit_reload_follows_package_alias_without_losing_a_good_worker(self):
        self.stop()
        alias = self.root / "opt/retinue"
        alias.parent.mkdir()

        def switch(target):
            link = alias.with_suffix(".new")
            link.symlink_to(target)
            link.replace(alias)

        def keg(version, source):
            binary = self.root / "Cellar/retinue" / version / "bin/retinue-daemon"
            binary.parent.mkdir(parents=True)
            shutil.copyfile(source, binary)
            binary.chmod(0o700)
            return binary

        first = keg("1", self.binary)
        switch(first.parents[1])
        self.server = n.start_daemon(self.root, binary=alias / "bin/retinue-daemon")
        self.listener = Path(self.path).stat().st_ino
        self.call("session")
        peer = self.connect()
        initial = self.query("read_notifications{}", peer)
        broken = keg("broken", "/bin/false")
        broken.write_bytes(b"\x7fELF")
        # Keeping the first keg available catches a reload pinned to its path.
        for target in (broken.parents[1], alias, self.root / "missing"):
            switch(target)
            self.reload(b"rejected")
            self.assertEqual(self.query("read_notifications{}", peer), initial)

        second = keg("2", self.binary)
        switch(second.parents[1])
        first.unlink()
        self.reload(b"replaced")
        self.assertEqual(peer.recv(1), b"")
        self.assertEqual(self.call(), "Fissure notifications: session")

    def test_reject_before_pause_and_resume_after_pause(self):
        peer = self.connect()
        self.call("persistent")
        read = n.encode("read_notifications{}")
        peer.sendall(read)
        initial = n.receive(peer)
        self.install("/bin/false")
        self.reload(b"rejected")
        peer.sendall(read)
        self.assertEqual(n.receive(peer), initial)

        self.install(__file__)
        self.reload(b"resumed")
        self.assertEqual(peer.recv(1), b"")
        self.assertEqual(self.call(), "Fissure notifications: persistent")
        self.call("session", "--if-revision", "1")
        self.install(n.daemon)
        self.reload(b"replaced")
        self.assertEqual(self.call("off", "--if-revision", "2"), "Fissure notifications: off")

    def test_transfer_waits_for_accepted_writer_and_keeps_queued_connections(self):
        writer, watcher = self.connect(), self.connect()
        mutation = n.identity(999)
        update = n.encode(f'set_notifications{{mode:PERSISTENT mutation_id:"{mutation}" expected_revision:0}}')
        read = n.encode("read_notifications{}")
        watcher.sendall(read)
        self.assertIn("epoch:", n.receive(watcher))
        with contextlib.closing(sqlite3.connect(self.db)) as blocker:
            blocker.execute("BEGIN IMMEDIATE")
            # An extra byte breaks single-credit flow. EOF proves the old
            # reactor saw the first edit, but the transaction cannot commit yet.
            writer.sendall(update + b"\0")
            self.assertEqual(writer.recv(1), b"")
            self.server.send_signal(signal.SIGHUP)
            self.assertEqual(watcher.recv(1), b"")
            queued = self.connect()
            queued.sendall(read)
            blocker.rollback()
        self.assertEqual(n.line(self.server.stdout), b"replaced")
        self.assertEqual(Path(self.path).stat().st_ino, self.listener)
        state = n.receive(queued)
        self.assertIn("mode: PERSISTENT", state)
        self.assertIn("revision: 1", state)
        self.assertEqual(self.call("persistent", "--if-revision", "0", "--mutation-id", mutation),
                         "Fissure notifications: persistent")
        self.call("off", "--if-revision", "1")

    def test_command_reconnects_by_epoch_on_identical_revision(self):
        task = subprocess.Popen([n.client, "--socket", self.path, "--json", "warframe",
                                 "notifications", "--watch"], stdout=subprocess.PIPE)
        self.addCleanup(task.stdout.close)
        self.addCleanup(task.wait, 3)
        self.addCleanup(task.terminate)
        self.assertEqual(json.loads(n.line(task.stdout))["fissures"]["mode"], "off")
        self.install(n.daemon)
        self.reload(b"replaced")
        self.assertEqual(json.loads(n.line(task.stdout))["fissures"]["mode"], "off")
        self.call("session")
        self.assertEqual(json.loads(n.line(task.stdout))["fissures"]["mode"], "session")

    def test_death_before_commit_releases_lease_and_retries_intent(self):
        writer = self.connect()
        mutation = n.identity(888)
        update = n.encode(f'set_notifications{{mode:PERSISTENT mutation_id:"{mutation}" expected_revision:0}}')
        with contextlib.closing(sqlite3.connect(self.db)) as blocker:
            blocker.execute("BEGIN IMMEDIATE")
            writer.sendall(update + b"\0")
            self.assertEqual(writer.recv(1), b"")
            self.stop(crash=True)
            self.start()
            self.assertEqual(self.call(), "Fissure notifications: off")
            blocker.rollback()
        args = ("--if-revision", "0", "--mutation-id", mutation)
        for _ in range(2):
            self.assertEqual(self.call("persistent", *args), "Fissure notifications: persistent")
        self.call("off", "--if-revision", "1")


if __name__ == "__main__":
    unittest.main(argv=[__file__])
