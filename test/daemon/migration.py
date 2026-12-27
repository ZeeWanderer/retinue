"""Exercise the offline importer without reading or writing installed state."""
import base64
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import unittest
import zlib

import notifications as n


# term_to_binary(..., [deterministic]), synthetic group with a nested source revision.
ARCHIVE = base64.b64decode(
    "g3QAAAACdwVnb2Fsc3QAAAABbQAAAANvbmV0AAAACG0AAAAKY3JlYXRlZF9hdG4GADWEwa+OAW0AAAAN"
    "ZGVmaW5pdGlvbl9pZG0AAAADYWJjbQAAAAJpZG0AAAADb25lbQAAAAdtZW1iZXJzbAAAAAF0AAAAAm0A"
    "AAACaWRtAAAAAWFtAAAACHNuYXBzaG90dAAAAAR3CWJ1aWxkYWJsZXcEdHJ1ZW0AAAABaWL///BgbQAA"
    "AARyYW5rRj/4AAAAAAAAbQAAAAV2YWx1ZXcEbnVsbGptAAAABG5hbWVtAAAABFRlc3RtAAAAB29wdGlv"
    "bnN0AAAAAW0AAAADb25lawADAQIDbQAAAAhyZXZpc2lvbmEDbQAAAAZzY2hlbWFhAXcGc2NoZW1hYQM=")
COMPRESSED = b"\x83P" + (len(ARCHIVE)-1).to_bytes(4, "big") + zlib.compress(ARCHIVE[1:])
# #{latest => #{{overframe, 42} => <<"abc">>}, goals => ..., schema => 2}
COMBINED = (b"\x83t\0\0\0\x03w\x06latestt\0\0\0\x01h\x02w\x09overframea*m\0\0\0\x03abc"
            + ARCHIVE[6:-1] + b"\x02")


class Import(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "notifications.json"
        self.destination = self.root / "private"
        self.store = self.destination / "state.db"

    def transfer(self, *, error=None):
        original = self.source.read_bytes()
        result = subprocess.run([n.daemon, "--import", self.destination, "--notifications", self.source],
                                timeout=4, capture_output=True)
        self.assertEqual(self.source.read_bytes(), original)
        self.assertFalse(list(self.destination.glob(".state-import-*")))
        if error:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(error, result.stderr)
        else:
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_transfers_policy_without_replacing_an_existing_store(self):
        settings = {"fissures": {"mode": "persistent", "filters": [
            {"location": "void", "type": "neo", "mode": "capture", "steelPath": "yes"},
            {"type": "axi", "steel_path": "no"}]}}
        self.source.write_text(json.dumps(settings))
        self.transfer()
        self.assertEqual(self.store.stat().st_mode & 0o777, 0o600)
        self.assertEqual(subprocess.check_output([n.daemon, "--check", self.destination]), b"revision 1\n")
        before = self.store.read_bytes()
        self.source.write_text('{"fissures":{"mode":"session","filters":[]}}')
        self.transfer(error=b"already exists")
        self.assertEqual(before, self.store.read_bytes())
        with n.start_daemon(self.destination) as server:
            try:
                self.transfer(error=b"in use")
                args = [n.client, "--socket", self.destination/"service-v1.sock", "--json",
                        "warframe", "notifications"]
                saved = json.loads(subprocess.check_output(args, timeout=4))
                self.assertEqual(saved["fissures"]["mode"], "persistent")
                self.assertEqual(saved["fissures"]["filters"], [settings["fissures"]["filters"][0],
                    {"type": "axi", "location": "all", "mode": "all", "steelPath": "no"}])
                changed = json.loads(subprocess.check_output(args + ["session", "--if-revision", "1"], timeout=4))
                self.assertEqual(changed["fissures"]["filters"], saved["fissures"]["filters"])
            finally:
                server.terminate()
                server.wait(4)

    def test_previous_installation_is_not_required(self):
        for i, archive in enumerate((ARCHIVE, COMPRESSED, COMBINED)):
            home = self.root / str(i)
            path = home / ".local/share/retinue/games/warframe/builds.term"
            source = home / ".config/retinue/games/warframe/notifications.json"
            if archive == COMBINED:
                path = home / ".local/state/wfcli/builds.term"
                source = home / ".config/wfcli/notifications.json"
            cache = home / ".cache/retinue/games/warframe/builds.term"
            for item in (path, source, cache):
                item.parent.mkdir(parents=True)
            path.write_bytes(archive)
            cache.write_bytes(b"ignored")
            source.write_text('{"fissures":{"mode":"session","filters":[{"type":"lith"}]}}')
            dest = home / "destination"
            args = [str(Path(n.daemon).absolute()), "--import", dest]
            env = dict(HOME=str(home), PATH="/nonexistent")
            subprocess.run(args, env=env, check=True, capture_output=True, timeout=3)
            self.assertEqual(path.read_bytes(), archive)
            self.assertEqual(cache.read_bytes(), b"ignored")
            with sqlite3.connect(dest / "state.db") as db:
                self.assertEqual(db.execute("SELECT type FROM notification_filter").fetchall(), [("lith",)])
                [(key, revision, document)] = db.execute("SELECT id,revision,document FROM build_group")
                self.assertEqual((key, revision), ("one", 3))
                self.assertEqual(json.loads(document), dict(schema=1, name="Test", id="one", revision=3,
                    definition_id="abc", created_at=1712345678901, options=dict(one=[1, 2, 3]),
                    members=[dict(id="a", snapshot=dict(buildable=True, i=-4000, rank=1.5, value=None))]))
            db.close()
            self.assertNotEqual(subprocess.run(args, env=env, capture_output=True).returncode, 0)

    def test_bad_archive_never_partially_imports_settings(self):
        self.source.write_text('{"fissures":{"mode":"session","filters":[]}}')
        builds = self.root / "builds.term"
        for data in (COMPRESSED[:-1], COMPRESSED+b"x", b"\x83P\xff\xff\xff\xff", ARCHIVE+b"x",
                     COMBINED.replace(b"h\x02", b"h\xff"), COMBINED.replace(b"latest", b"future"),
                     ARCHIVE[:-1], ARCHIVE.replace(b"schemaa\x03", b"schemaa\x04"),
                     ARCHIVE.replace(b"one", b"bad", 1), b"\x83t\xff\xff\xff\xff"):
            builds.write_bytes(data)
            run = subprocess.run([n.daemon, "--import", self.destination, "--builds", builds,
                                  "--notifications", self.source], timeout=3, capture_output=True)
            self.assertEqual(run.returncode, 1, run.stderr)
            self.assertFalse(self.store.exists())
            self.assertFalse(list(self.destination.glob(".state-import-*")))
            self.assertEqual(builds.read_bytes(), data)

    def test_orphaned_recovery_files_are_preserved(self):
        self.destination.mkdir(mode=0o700)
        self.source.write_text('{"fissures":{"mode":"session","filters":[]}}')
        for suffix in ("-journal", "-wal", "-shm"):
            with self.subTest(suffix=suffix):
                sidecar = self.destination / ("state.db" + suffix)
                sidecar.write_bytes(b"recoverable")
                self.transfer(error=b"recovery files exist")
                self.refuse_start(b"recovery files exist")
                self.assertFalse(self.store.exists())
                self.assertEqual(sidecar.read_bytes(), b"recoverable")
                sidecar.unlink()

    def refuse_start(self, message):
        result = subprocess.run([n.daemon, "--directory", self.destination], timeout=4, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(message, result.stderr)

    def test_does_not_initialize_an_unversioned_existing_store(self):
        self.destination.mkdir(mode=0o700)
        db = sqlite3.connect(self.store)
        db.execute("CREATE TABLE prior(data TEXT)")
        db.close()
        before = self.store.read_bytes()
        self.refuse_start(b"incompatible service database")
        self.assertEqual(self.store.read_bytes(), before)

    def test_incomplete_unknown_or_ambiguous_input_never_publishes(self):
        for value in ['{', '{}', '{"fissures":{"mode":"bad","filters":[]}}',
                      '{"fissures":{"mode":"off","mode":"session","filters":[]}}',
                      '{"fissures":{"mode":"off","filters":[{"location":false}]}}',
                      '{"fissures":{"mode":"off","filters":[{"steelPath":"no","steel_path":"yes"}]}}',
                      '{"fissures":{"mode":"off","filters":[{"new_field":"something"}]}}',
                      json.dumps({"fissures": {"mode": "off", "filters": [{}] * 513}}),
                      json.dumps({"fissures": {"mode": "off", "filters": [{"type": "x" * 1025}]}}),
                      '{"fissures":{"mode":"off","filters":[{"type":"a\\u0000b"}]}}']:
            with self.subTest(value=value):
                self.source.write_text(value)
                self.transfer(error=b"invalid notification")
                self.assertFalse(self.store.exists())
        self.source.write_text('{"fissures":{"mode":"off","filters":[]}}')
        self.transfer()


if __name__ == "__main__":
    unittest.main(argv=[__file__])
