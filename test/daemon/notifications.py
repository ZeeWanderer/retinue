"""Launch both C++ programs against a private directory, never the installed daemon."""
import contextlib
from collections import Counter
import json
import os
from pathlib import Path
import select
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock

daemon, client, protoc = sys.argv[1:]
schema = Path(__file__).resolve().parents[2] / "src/protocol"


def protocol(mode, message, data, source="service.proto"):
    # Loading the test compiler and schema is not part of the peer's response deadline.
    command = [protoc, f"--{mode}=retinue.local.v1.{message}", source]
    return subprocess.run(command, input=data, cwd=schema, capture_output=True,
                          check=True, timeout=15).stdout


def encode(operation, version=1, request=1):
    body = f"version:{version} id:{request} {operation}".encode()
    raw = protocol("encode", "Request", body)
    return struct.pack("!I", len(raw)) + raw


def read_exact(s, size):
    data = bytearray()
    while len(data) < size:
        part = s.recv(size - len(data))
        assert part, f"EOF at {len(data)} of {size} bytes"
        data.extend(part)
    return data


def receive(s, limit=65536):
    prefix = read_exact(s, 4)
    size, = struct.unpack("!I", prefix)
    assert 0 < size <= limit
    payload = read_exact(s, size)
    return protocol("decode", "Response", payload).decode()


def line(stream):
    assert select.select([stream], [], [], 4)[0], "timed out waiting for service"
    return stream.readline().strip()


def start_daemon(directory, *, binary=daemon, env=None):
    process = subprocess.Popen([binary, "--directory", directory], stdout=subprocess.PIPE, env=env)
    try:
        # Cold store setup precedes the supervisor's two 5 s worker handshakes.
        if not select.select([process.stdout], [], [], 15)[0]:
            raise AssertionError(f"daemon {process.pid} did not signal readiness in 15 s")
        status = process.stdout.readline().strip()
        if status != b"ready":
            raise AssertionError(f"daemon {process.pid} failed startup: {status!r}, exit={process.poll()}")
        return process
    except BaseException:
        # The fixture only owns a running daemon after the readiness handshake.
        process.kill()
        process.wait()
        process.stdout.close()
        raise


def identity(index, age=0):
    return f"{int(time.time())-age}:{index:032x}"


def wait_snapshot(server):
    """Sample only this fixture's supervisor and generations, never request data."""
    if server is None or server.poll() is not None:
        return "fixture daemon stopped"
    owner = str(server.pid)
    summary = []
    try:
        children = Path(f"/proc/{owner}/task/{owner}/children").read_text().split()
        for pid in [owner, *children]:
            waits = Counter()
            for task in Path(f"/proc/{pid}/task").iterdir():
                with contextlib.suppress(OSError):
                    state = (task / "stat").read_text().rsplit(")", 1)[1].split()[0]
                    channel = (task / "wchan").read_text().strip()
                    waits[f"{state}:{channel}"] += 1
            summary.append(f"{'supervisor' if pid == owner else 'generation'} {pid}: {dict(waits)}")
    except OSError as error:
        summary.append(f"waits unavailable ({type(error).__name__})")
    return "; ".join(summary)


class Harness:
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.path = str(self.root / "service-v1.sock")
        self.db = self.root / "state.db"
        self.server = None
        self.addCleanup(self.stop)
        self.start()

    def start(self):
        self.server = start_daemon(self.root)

    def stop(self, crash=False):
        if self.server is None:
            return
        if crash:
            self.server.kill()
        else:
            self.server.terminate()
        try:
            rc = self.server.wait(timeout=3)
        except subprocess.TimeoutExpired as error:
            error.add_note(wait_snapshot(self.server))
            self.server.kill()
            self.server.wait()
            raise
        finally:
            self.server.stdout.close()
            self.server = None
        if not crash:
            self.assertEqual(rc, 0)

    def connect(self):
        peer = socket.socket(socket.AF_UNIX)
        peer.settimeout(3)
        peer.connect(self.path)
        self.addCleanup(peer.close)
        return peer

    def query(self, operation, peer=None):
        if peer is None:
            with self.connect() as connection:
                return self.query(operation, connection)
        try:
            peer.sendall(encode(operation))
            return receive(peer)
        except TimeoutError as error:
            error.add_note(wait_snapshot(self.server))
            raise

    def call(self, *flags, failure=None):
        run = subprocess.run([client, "--socket", self.path, "warframe", "notifications", *flags],
                             capture_output=True, timeout=4, text=True)
        if failure:
            self.assertNotEqual(run.returncode, 0)
            self.assertIn(failure, run.stderr)
        else:
            self.assertEqual(run.returncode, 0, run.stderr)
        return run.stdout.strip()

class FixtureFailures(unittest.TestCase):
    def test_wait_diagnostic_excludes_payload(self):
        harness = Harness()
        harness.server = Mock(pid=os.getpid())
        harness.server.poll.return_value = None
        reader, silent = socket.socketpair()
        with reader, silent:
            reader.settimeout(0.01)
            with self.assertRaises(TimeoutError) as caught:
                harness.query('read_builds { id:"private-name" }', reader)
        note = caught.exception.__notes__[0]
        self.assertIn("supervisor", note)
        self.assertNotIn("private-name", note)

    def test_shutdown_timeout_reaps_before_propagating(self):
        harness = Harness()
        process = harness.server = Mock()
        process.wait.side_effect = [subprocess.TimeoutExpired("fixture", 3), -9]
        with self.assertRaises(subprocess.TimeoutExpired):
            harness.stop()
        process.kill.assert_called_once()
        self.assertEqual(process.wait.call_count, 2)
        process.stdout.close.assert_called_once()
        self.assertIsNone(harness.server)


class Service(Harness, unittest.TestCase):
    def test_cli_commands_and_option_scope(self):
        def run(*args):
            return subprocess.run([client, *args], capture_output=True, text=True, timeout=3,
                                  env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
        help_page = run("warframe", "notifications", "--help")
        self.assertEqual(help_page.returncode, 0)
        for value in ("session", "persistent", "--watch"):
            self.assertIn(value, help_page.stdout)
        self.assertEqual(run("warframe").stdout, run("warframe", "--help").stdout)
        edit_help = run("warframe", "notifications", "session", "--help").stdout
        self.assertIn("retinue warframe notifications session", edit_help)
        self.assertIn("--if-revision", edit_help)
        self.assertNotIn("--watch", edit_help)
        for command in ("fissures", "foundry"):
            self.assertIn("--watch", run("warframe", command, "--help").stdout)
        self.assertEqual(run("warframe", "notifications").stdout.strip(), "Fissure notifications: off")
        for args in (["notifications", "--watch", "session"], ["notifications", "--if-revision", "1"],
                     ["notifications", "off", "--if-revision", "-1"], ["foundry", "--mutation-id", "wrong"],
                     ["notifications", "typo"], ["notifications", "off", "--json", "--json"]):
            result = run("warframe", *args)
            self.assertNotEqual(result.returncode, 0, args)
            self.assertTrue(result.stderr)
        self.assertEqual(self.call(), "Fissure notifications: off")

    def test_managed_start_requires_an_activated_listener(self):
        with tempfile.TemporaryDirectory() as path:
            failed = subprocess.run([daemon, "--activated", path], env={}, capture_output=True, timeout=3)
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn(b"listener", failed.stderr)
            self.assertFalse(list(Path(path).iterdir()))

    def test_cli_and_recovery(self):
        self.assertEqual(self.call(), "Fissure notifications: off")
        mutation = identity(21)
        args = ("--mutation-id", mutation, "--if-revision", "0")
        first = self.call("session", *args, "--json")
        self.assertEqual(json.loads(first), {"fissures": {"mode": "session", "filters": [
            {"location": "all", "type": "all", "mode": "all", "steelPath": "all"}]}})
        self.call("persistent", "--if-revision", "1")
        self.assertEqual(self.call("session", *args, "--json"), first)
        self.call("off", *args, failure="reused")
        self.call("off", "--if-revision", "1", failure="revision changed")
        self.call("off", "--mutation-id", identity(22, 90000), failure="recovery window")
        self.assertEqual(self.call(), "Fissure notifications: persistent")
        self.assertEqual(subprocess.check_output([daemon, "--check", self.root]), b"revision 2\n")
        self.stop(crash=True)
        self.start()
        self.assertEqual(self.call("session", *args, "--json"), first)
        self.assertEqual(self.call(), "Fissure notifications: persistent")
        self.call("off", "--if-revision", "2")

    def test_build_groups_edit_only_addressed_fields_and_keep_receipts(self):
        def query(body):
            peer = self.connect()
            peer.sendall(encode(body))
            return receive(peer)

        def edit(key, kind, revision, args=""):
            return query(f'edit_build {{ mutation_id:"{key}" id:"g" revision:{revision} kind:{kind} {args} }}')

        create = 'name:"Test" definition:"Frame"'
        self.assertIn("revision: 1", edit(identity(200), "CREATE", 0, create))
        self.assertIn("CONFLICT", edit(identity(201), "CREATE", 0, create))
        member = dict(id="m", name="old", snapshot=dict(rank=2, options=[None, False, "a"]))
        doc = 'member:"m" document:' + json.dumps(json.dumps(member))
        key = identity(202)
        self.assertIn("revision: 2", edit(key, "PUT_MEMBER", 1, doc))
        self.assertIn("INVALID", edit(identity(203), "PUT_MEMBER", 2, doc.replace('member:"m"', 'member:"z"')))
        self.assertIn("REUSED_ID", edit(key, "RENAME", 1, 'name:"no"'))
        self.assertIn("revision: 3", edit(identity(204), "RENAME", 2, 'name:"new"'))
        self.assertNotIn("document:", query("read_builds {}"))
        self.assertIn('name: "new"', query('read_builds { id:"g" }'))
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            state = json.loads(db.execute("SELECT document FROM build_group WHERE id='g'").fetchone()[0])
            self.assertEqual(state["members"], [member])
            self.assertEqual((state["revision"], state["name"]), (3, "new"))
        self.start()
        self.assertIn("revision: 2", edit(key, "PUT_MEMBER", 1, doc))
        self.assertIn("CONFLICT", edit(identity(205), "DELETE_GROUP", 2))
        self.assertIn("revision: 4", edit(identity(206), "REMOVE_MEMBER", 3, 'member:"m"'))
        self.assertIn("revision: 5", edit(identity(207), "DELETE_GROUP", 4))
        self.assertNotIn("groups {", query("read_builds {}"))
        self.assertIn("CONFLICT", edit(identity(208), "CREATE", 0, create))

    def test_edit_replays_original_ordered_filters_across_restart(self):
        def change(key, *tiers):
            filters = "".join(f'filters {{ type:"{tier}" location:"all" mode:"all" steel_path:"all" }}'
                              for tier in tiers)
            peer = self.connect()
            peer.sendall(encode(f'set_notifications {{ mutation_id:"{key}" mode:OFF {filters} }}'))
            return receive(peer)
        a, b = identity(100), identity(101)
        original = change(a, "lith", "meso")
        self.assertIn("revision: 1", original)
        self.assertLess(original.index("lith"), original.index("meso"))
        self.assertIn("revision: 2", change(b, "neo"))
        self.stop()
        self.start()
        replay = change(a, "lith", "meso")
        self.assertIn("revision: 1", replay)
        self.assertLess(replay.index("lith"), replay.index("meso"))
        self.assertNotIn("neo", replay)
        self.assertIn("REUSED_ID", change(a, "meso", "lith"))
        self.assertIn("REUSED_ID", change(a))
        peer = self.connect()
        peer.sendall(encode("read_notifications {}"))
        self.assertIn("neo", receive(peer))

    def prepare_v2_store(self):
        key = identity(102)
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.executescript("""
                DROP TABLE resolution_audit;
                DROP TABLE resolution_issue;
                DROP TABLE capture_observation;
                DROP TABLE resolved_incident;
                DROP TABLE remote_effect;
                DROP TABLE incidents;
                DROP TABLE build_receipt;
                DROP TABLE retired_group;
                ALTER TABLE notification_receipt DROP COLUMN changed_filters;
                DROP TABLE notification_filter;
                CREATE TABLE notification_filter(position INTEGER PRIMARY KEY,location TEXT,mode TEXT,
                                                 steel_path TEXT,type TEXT) STRICT;
                INSERT INTO notification_filter VALUES(0,'all','all','all','lith');
                UPDATE notification_policy SET revision=1;
                PRAGMA user_version=2;
            """)
            db.execute("INSERT INTO notification_receipt VALUES(?,?,?,0,1)", (key, int(time.time()), ""))
            db.commit()
        return key

    def test_failed_final_upgrade_preserves_the_original_schema_and_receipts(self):
        key = self.prepare_v2_store()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            # A name collision only at the v4 step must also undo the v3 migration.
            db.execute("CREATE TABLE remote_effect(custom TEXT)")
            db.commit()
            result = subprocess.run([daemon, "--directory", self.root], timeout=10, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"upgrade remote effects", result.stderr)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (2,))
            self.assertEqual(db.execute("SELECT * FROM notification_filter").fetchall(),
                             [(0, "all", "all", "all", "lith")])
            self.assertEqual(db.execute("SELECT identity FROM notification_receipt").fetchall(), [(key,)])
            self.assertEqual(db.execute("SELECT name FROM sqlite_schema WHERE name='incidents'").fetchall(), [])
            db.execute("DROP TABLE remote_effect")
            db.commit()
        self.start()
        self.assertIn("lith", self.query("read_notifications {}"))

    def test_probe_is_read_only_and_writer_upgrades_immutable_filter_store(self):
        key = self.prepare_v2_store()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            subprocess.run([daemon, "--check", self.root], check=True, capture_output=True, timeout=3)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (2,))
        self.start()
        peer = self.connect()
        peer.sendall(encode(f'set_notifications {{ mutation_id:"{key}" mode:OFF }}'))
        replay = receive(peer)
        self.assertIn("lith", replay)
        self.assertIn("revision: 1", replay)
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (10,))

    def test_subscriber_recovers_after_unread_receipt(self):
        watcher = self.connect()
        watcher.sendall(encode("watch_notifications{}"))
        initial = receive(watcher)
        epoch = int(initial.split("epoch: ")[1].splitlines()[0])
        watcher.sendall(encode(f"watch_notifications{{applied{{epoch:{epoch}}}}}",request=2))
        self.assertFalse(select.select([watcher], [], [], .05)[0])
        mutation = identity(23)
        writer = self.connect()
        writer.sendall(encode(f'set_notifications{{mode:SESSION mutation_id:"{mutation}" expected_revision:0}}'))
        self.assertIn("revision: 1", receive(watcher))
        self.stop(crash=True)
        writer.close()  # The caller never received the reply.
        self.start()
        self.assertEqual(self.call("session", "--mutation-id", mutation, "--if-revision", "0"),
                         "Fissure notifications: session")
        resumed = self.connect()
        resumed.sendall(encode(f"watch_notifications{{applied{{epoch:{epoch} revision:1}}}}"))
        baseline = receive(resumed)
        self.assertNotIn(f"epoch: {epoch}\n", baseline)
        self.assertIn("revision: 1", baseline)
        new_epoch = int(baseline.split("epoch: ")[1].splitlines()[0])
        for verb in ("off", "session", "off", "persistent"):
            self.call(verb)
        resumed.sendall(encode(f"watch_notifications{{applied{{epoch:{new_epoch} revision:1}}}}"))
        latest = receive(resumed)
        self.assertIn("revision: 5", latest)
        self.assertIn("mode: PERSISTENT", latest)

    def test_cli_watch(self):
        watch = subprocess.Popen([client, "--socket", self.path, "--json", "warframe",
                                  "notifications", "--watch"], stdout=subprocess.PIPE)
        try:
            self.assertEqual(json.loads(line(watch.stdout))["fissures"]["mode"], "off")
            self.call("session")
            self.assertEqual(json.loads(line(watch.stdout))["fissures"]["mode"], "session")
            self.stop(crash=True)
            self.start()
            self.assertEqual(json.loads(line(watch.stdout))["fissures"]["mode"], "session")
            self.call("persistent")
            self.assertEqual(json.loads(line(watch.stdout))["fissures"]["mode"], "persistent")
        finally:
            watch.terminate()
            watch.wait(timeout=3)
            watch.stdout.close()

    def test_store_contention_and_crash(self):
        mutation = identity(24)
        with contextlib.closing(sqlite3.connect(self.db)) as lock:
            lock.execute("BEGIN IMMEDIATE")
            peer = self.connect()
            peer.sendall(encode(f'set_notifications{{mode:SESSION mutation_id:"{mutation}"}}'))
            self.assertFalse(select.select([peer], [], [], .1)[0])
            self.assertEqual(self.call(), "Fissure notifications: off")
            self.stop(crash=True)
        self.start()
        self.assertEqual(self.call(), "Fissure notifications: off")
        self.call("session", "--if-revision", "0", "--mutation-id", mutation)

    def test_v5_probe_does_not_write_and_upgrade_preserves_policy(self):
        self.assertIn("notifications", self.query(f'set_notifications{{mode:SESSION mutation_id:"{identity(705)}"}}'))
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.executescript("DROP TABLE resolution_audit; DROP TABLE resolution_issue; "
                             "ALTER TABLE capture_observation DROP COLUMN expires_ms; PRAGMA user_version=5;")
            subprocess.run([daemon, "--check", self.root], check=True, capture_output=True, timeout=3)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (5,))
            self.assertEqual(db.execute("SELECT name FROM sqlite_schema WHERE name LIKE 'resolution_%'").fetchall(), [])
        self.start()
        self.assertIn("SESSION", self.query("read_notifications {}"))
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (10,))
            self.assertEqual(db.execute("SELECT count(*) FROM resolution_issue").fetchone(), (0,))

    def test_admission_and_schema(self):
        other = subprocess.run([daemon, "--directory", self.root], capture_output=True, timeout=3)
        self.assertNotEqual(other.returncode, 0)
        fragmented = self.connect()
        read = encode("read_notifications{}")
        fragmented.sendall(read[:2])
        self.assertEqual(self.call(), "Fissure notifications: off")
        fragmented.sendall(read[2:])
        self.assertIn("notifications {", receive(fragmented))
        fragmented.sendall(encode("read_notifications{}",version=9))
        self.assertIn("INCOMPATIBLE", receive(fragmented))
        fragmented.sendall(struct.pack("!I", 257 * 1024 + 1))
        self.assertEqual(fragmented.recv(1), b"")
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.execute("PRAGMA user_version=20")
        for command in ("--check", "--directory"):
            result = subprocess.run([daemon, command, self.root], capture_output=True, timeout=3)
            self.assertNotEqual(result.returncode, 0)
        self.assertFalse(Path(self.path).exists())
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (20,))

    def test_member_add_is_immutable_and_replays_noop_across_upgrade_and_restart(self):
        def command(number, revision, edit):
            return (f'edit_build {{ mutation_id:"{identity(number)}" id:"g" revision:{revision} '
                    f'kind:{edit} }}')

        def add(xp, fingerprint):
            version = dict(id="m", kind="player_config", snapshot=dict(
                definition_id="Frame", xp=xp, fingerprint=fingerprint))
            return 'PUT_MEMBER member:"m" document:' + json.dumps(json.dumps(version))

        self.assertIn("revision: 1", self.query(command(211, 0, 'CREATE name:"Builds" definition:"Frame"')))
        first = command(212, 1, add(3, "a" * 64))
        self.assertIn("revision: 2", self.query(first))
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.executescript("ALTER TABLE build_receipt DROP COLUMN revision; PRAGMA user_version=8;")
            db.execute("INSERT INTO build_plan(id,revision,schema,equipment,mods,copy,instance) "
                       "VALUES('g',2,1,1,1,1,'copy')")
            db.commit()
            subprocess.run([daemon, "--check", self.root], check=True, capture_output=True, timeout=3)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (8,))
        self.start()
        self.assertIn("revision: 2", self.query(first))
        repeat = command(213, 2, add(4, "a" * 64))
        self.assertIn("revision: 2", self.query(repeat))
        self.assertIn("CONFLICT", self.query(command(214, 2, add(4, "b" * 64))))
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (10,))
            self.assertEqual(db.execute("SELECT revision FROM build_plan WHERE id='g'").fetchone(), (2,))
            saved = json.loads(db.execute("SELECT document FROM build_group WHERE id='g'").fetchone()[0])
            self.assertEqual([m["snapshot"]["xp"] for m in saved["members"]], [3])
        self.assertIn("revision: 3", self.query(command(215, 2, 'RENAME name:"Next"')))
        self.stop()
        self.start()
        self.assertIn("revision: 2", self.query(repeat))
        self.assertIn("REUSED_ID", self.query(repeat.replace('"m"', '"other"')))
        self.assertIn("revision: 3", self.query('read_builds { id:"g" }'))

    def test_compatible_version_with_missing_receipt_store_fails_probe(self):
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db:
            db.execute("DROP TABLE notification_receipt")
        probe = subprocess.run([daemon, "--check", self.root], capture_output=True, timeout=3)
        self.assertNotEqual(probe.returncode, 0)
        self.assertIn(b"receipt", probe.stderr)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
