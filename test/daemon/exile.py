"""PoE2 snapshots and progress observed through the service wire."""
from functools import partial
import json
import os
import re
import subprocess
import select
import time
import unittest
from unittest.mock import patch

import notifications as n
from foundry import attach


def after(reply):
    return re.search(r"cursor \{([^}]+)\}", reply)[1]


def sample(sequence, *, at=None, name="One", local=True, xp=100, level=1, gold=20, life=1,
           zone=1, scene="in_game", profession=None, extra=""):
    def number(key, value):
        return "" if value is None else f"{key}:{value}"
    at = at if at is not None else 1000*sequence
    fields = f'scene:"{scene}" {extra}'
    if name:
        job = f' profession:"{profession}"' if profession is not None else ""
        fields += (f' player {{name:"{name}"{job} level:{level} {number("experience", xp)} '
                   f'{number("gold", gold)} {number("life", life)}}}')
        if local:
            fields += f' social {{local {{character:"{name}" account:"a" league:"Test"}}}}'
    if zone:
        fields += f' area {{name:"Area{zone}" key:{zone} town:{int(zone == 1)}}}'
    return f"observe_exile {{ sequence:{sequence} observed_ms:{at} sample {{ {fields} }} }}"


def population(address, life):
    return ('entities {tree:65536 area:1 count:1 unique {id:1 name:"Unique" '
            f'address:{address} life:{life}}}}}')


def publish(peer, message):
    peer.sendall(n.encode(message))
    return n.receive(peer)


def watch_request(previous=None, events=True):
    credit = "applied {" + after(previous) + "}" if previous else ""
    return n.encode(f"watch_exile {{ {credit} events:{int(events)} }}")


class Exile(n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))

    def read(self, previous=None, events=False):
        with self.connect() as peer:
            peer.sendall(watch_request(previous, events))
            return n.receive(peer, 4 << 20)

    def send(self, sequence, **fields):
        self.assertIn("receipt {", publish(self.player, sample(sequence, **fields)))

    def test_session_and_event_tools_share_progress_without_empty_watch_updates(self):
        cli = [n.client, "--json", "--socket", self.path, "poe2"]
        self.send(1, at=1000, xp=100, gold=20)
        with subprocess.Popen(cli + ["events", "--watch"], stdout=subprocess.PIPE) as stream:
            try:
                initial = json.loads(n.line(stream.stdout))
                self.assertTrue(initial["connected"])
                self.assertEqual({e["sequence"] for e in initial["events"]}, {1})
                self.send(2, at=2000, xp=100, gold=20)
                self.send(3, at=61000, xp=200, gold=0, life=0)
                events = json.loads(n.line(stream.stdout))["events"]
                self.assertEqual({e["sequence"] for e in events}, {3})
                self.assertEqual({e["kind"] for e in events}, {"xp", "gold", "death"})
                gold = next(e for e in events if e["kind"] == "gold")
                self.assertEqual((gold["before"], gold["after"]), (20, 0))
                current = json.loads(subprocess.check_output(cli + ["session"], timeout=3))
                self.assertEqual(current["snapshot"]["player"]["life"], 0)
                self.assertEqual(current["identity"]["league"], "Test")
                self.assertEqual(current["progress"]["session"]["net_gold"], -20)
                self.assertEqual(current["progress"]["session"]["deaths"], 1)
                self.assertEqual(current["progress"]["xp_per_hour"], 6000)
                self.assertNotIn("events", current)
                human = subprocess.check_output([n.client, "--socket", self.path, "poe2", "session"], timeout=3)
                self.assertIn(b"Net gold: -20", human)
                self.player.close()
                lost = json.loads(n.line(stream.stdout))
                self.assertFalse(lost["connected"])
                self.assertTrue(lost["gap"])
                self.assertEqual(lost["events"], [])
            finally:
                stream.terminate()

    def test_scopes_retries_and_lease_loss(self):
        wf = self.connect()
        self.assertIn("WARFRAME", attach(wf))
        self.assertIn("CONFLICT", publish(wf, sample(1)))
        self.assertIn("CONFLICT", publish(self.connect(), sample(1)))
        self.send(1)
        result = self.read()
        peer = self.connect()
        peer.sendall(watch_request(result))
        self.send(1)
        self.assertIn("CONFLICT", publish(self.player, sample(1, xp=50)))
        self.assertIn("CONFLICT", publish(self.player, sample(2, at=1)))
        self.assertFalse(select.select([peer], [], [], 0.05)[0])
        self.player.close()
        lost = n.receive(peer)
        self.assertIn("gap: true", lost)
        self.assertNotIn("latest {", lost)
        self.assertNotIn("lease {", lost)
        self.assertNotIn("identity {", lost)
        self.assertIn("WARFRAME", publish(self.connect(), "read_session { game:WARFRAME }"))
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        self.send(1, name="Two")
        self.assertNotIn("One", self.read(events=True))

    def test_restart_is_lease_scoped_and_rebases_progress_without_replaying_events(self):
        self.send(1)
        request = "restart_exile { observed {" + after(self.read()) + "} }"
        self.assertIn("CONFLICT", publish(self.connect(), request))
        with self.connect() as wf:
            self.assertIn("WARFRAME", attach(wf))
            self.assertIn("CONFLICT", publish(wf, request))
        self.send(2, at=61000, xp=200, gold=35, zone=2)
        before = self.read()
        self.assertIn("xp_per_hour: 6000", before)
        with self.connect() as watcher:
            watcher.sendall(watch_request(before))
            self.assertIn("receipt {", publish(self.player, request))
            update = n.receive(watcher)
        self.assertIn('name: "Area2"', update)
        self.assertIn('character: "One"', update)
        self.assertIn("net_xp: 0", update)
        self.assertNotIn("xp_per_hour:", update)
        self.assertNotIn("recent {", update)
        self.assertNotIn("events {", update)
        self.assertIn("CONFLICT", publish(self.player, request))
        self.send(3, at=62000, xp=210, gold=31, zone=2)
        current = self.read()
        self.assertIn("net_xp: 10", current)
        self.assertIn("net_gold: -4", current)
        self.send(4, at=63000, name="Two")
        stale = "restart_exile { observed {" + after(current) + "} }"
        self.assertIn("CONFLICT", publish(self.player, stale))

    def test_balances_area_and_death(self):
        self.send(1, at=1000, xp=100, gold=20)
        first = self.read()
        self.send(2, at=61000, xp=200, gold=18, life=0)
        progress = self.read(first, True)
        self.assertIn("xp_per_hour: 6000", progress)
        self.assertIn("eta_seconds: 195", progress)
        self.assertIn("net_xp: 100", progress)
        self.assertIn("net_gold: -2", progress)
        self.assertIn("kind: DEATH", progress)
        self.send(3, at=61500, name=None, zone=None, scene="loading")
        self.assertNotIn("progress {", self.read())
        self.send(4, at=63000, zone=2, xp=240, gold=25)
        visits = self.read()
        self.assertIn("net_xp: 140", visits)
        self.assertIn("town_ms: 60500", visits)
        self.assertIn("completed: 1", visits)
        self.assertIn("net_gold: -2", visits.split("recent {")[1])
        self.assertIn("deaths: 1", visits)

    def test_missing_is_not_zero_or_exit(self):
        self.send(1)
        self.send(2, xp=525, gold=None, life=None, local=False)
        missing = self.read()
        self.assertIn('field: "experience"', missing)
        self.assertNotIn("net_xp:", missing)
        self.assertNotIn("net_gold:", missing)
        self.assertIn('league: "Test"', missing)
        self.assertIn("receipt", publish(self.player, 'observe_exile {sequence:3 observed_ms:3000 error:"busy"}'))
        failed = self.read()
        self.assertIn('error: "busy"', failed)
        self.assertNotIn("progress {", failed)
        self.assertIn('league: "Test"', failed)
        self.send(4, xp=300, gold=5, life=0)
        restored = self.read(missing, True)
        self.assertIn("net_xp: 200", restored)
        self.assertIn("net_gold: -15", restored)
        self.assertNotIn("kind: DEATH", restored)
        self.send(5, name="Next", xp=350)
        changed = self.read(restored, True)
        self.assertIn("gap: true", changed)
        self.assertNotIn("One", changed)
        self.assertNotIn("net_xp: 250", changed)

    def test_event_credit_and_population_identity(self):
        self.send(1, extra=population(70000, 1))
        a = self.read()
        self.send(2, extra=population(80000, 0))
        b = self.read(a, True)
        self.assertNotIn("UNIQUE_DEATH", b)
        self.send(3, extra=population(80000, 5))
        self.send(4, extra=population(80000, 0))
        c = self.read(b, True)
        self.assertEqual(c.count("kind: UNIQUE_DEATH"), 1)
        self.assertIn("address: 80000", c)
        self.send(6, life=0)
        d = self.read(c, True)
        self.assertIn("gap: true", d)
        self.assertNotIn("kind: DEATH", d)
        self.assertIn("INVALID", publish(self.player, sample(7, extra=population(1, 0))))
        self.assertIn("INVALID", publish(self.player, sample(7, extra=population(80000, 0), zone=2)))
        self.assertIn("INVALID", publish(self.player, sample(7, extra='panels {name:"bogus"}')))

    def test_retention_gap_distinct_from_incremental_read(self):
        self.send(1)
        baseline = self.read()
        for i in range(2, 34):
            toggle = int(i % 2)
            panels = " ".join(f'panels {{name:"{key}" visible:{toggle}}}'
                              for key in ("inventory", "stash", "passive_tree", "character_sheet", "market"))
            self.send(i, xp=50+i, extra=panels)
        late = self.read(baseline, True)
        self.assertIn("gap: true", late)
        self.assertEqual(late.count("events {"), 128)
        self.send(34, xp=84)
        delta = self.read(late, True)
        self.assertNotIn("gap: true", delta)
        self.assertEqual(delta.count("kind: XP"), 1)
        self.stop()
        self.start()
        history = self.terminal("events")
        self.assertEqual(len(history["events"]), 128)
        self.assertEqual(history["events"][-1]["sequence"], 34)

    def terminal(self, feed):
        return json.loads(subprocess.check_output(
            [n.client, "--socket", self.path, "--json", "poe2", feed], timeout=4))

    def disconnect(self):
        before = self.read()
        self.player.close()
        lost = self.read(before, True)
        self.assertIn("gap: true", lost)
        self.assertNotIn("latest {", lost)
        self.assertNotIn("events {", lost)

    def check_restart(self, live, events):
        self.stop()
        self.start()
        saved = self.terminal("session")
        batch = self.terminal("events")
        self.assertEqual(saved["sequence"], live["sequence"])
        self.assertEqual(saved["snapshot"], live["snapshot"])
        self.assertEqual(batch["events"], events)
        for feed, expected in (("session", saved), ("events", batch)):
            self.assertTrue(expected["historical"])
            self.assertFalse(expected["connected"])
            self.assertEqual(expected["observed_ms"], live["observed_ms"])
            # The service-only build does not require Inspect.
            if binary := os.getenv("RETINUE_TEST_INSPECT"):
                output = subprocess.check_output(
                    [binary, "daemon", "subscribe", feed, "--game", "poe2", "--limit", "1"],
                    env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path), timeout=5)
                message = json.loads(output.splitlines()[0])["data"]["message"]
                message.pop("epoch")
                message.pop("revision")
                self.assertEqual(message, expected)

    def test_same_name_class_change_breaks_death_continuity(self):
        self.send(1, profession="Monk", life=7, extra=population(70000, 5))
        self.send(2, profession="Witch", life=0, extra=population(70000, 0))
        live = self.terminal("session")
        self.assertEqual(live["snapshot"]["player"]["class"], "Witch")
        self.assertEqual(live["progress"]["session"]["deaths"], 0)
        self.assertEqual(live["progress"]["current"]["totals"]["deaths"], 0)
        events = self.terminal("events")["events"]
        self.assertFalse(any(e["kind"] in ("death", "unique_death") for e in events))
        changes = [e for e in events if e["kind"] == "character" and e["sequence"] == 2]
        self.assertEqual(len(changes), 1)
        self.assertEqual((changes[0]["subject"], changes[0]["before"], changes[0]["after"]),
                         ("One", "One (Monk)", "One (Witch)"))
        self.disconnect()
        self.check_restart(live, events)

    def fail_scheduled_save(self):
        self.send(1)
        self.stop()
        self.player.close()
        log = self.root / "daemon.log"
        with log.open("wb") as stream, patch.object(subprocess, "Popen", partial(subprocess.Popen, stderr=stream)):
            self.start()
        self.assertEqual(self.terminal("session")["sequence"], 1)
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        # Block rename even as root. Wait for the first scheduled save, not a lease flush.
        path = self.root / "poe2" / "session.pb"
        previous = path.rename(path.with_suffix(".previous"))
        path.mkdir()
        self.send(2, xp=200)
        deadline = time.monotonic() + 4
        while b"PoE2: unable to cache observation history" not in (errors := log.read_bytes()):
            self.assertLess(time.monotonic(), deadline, errors)
            time.sleep(0.02)
        return path, previous

    def test_identical_retry_after_failed_checkpoint_preserves_evidence_once(self):
        path, previous = self.fail_scheduled_save()
        live = self.terminal("session")
        events = self.terminal("events")["events"]
        self.assertEqual([e["after"] for e in events if e["kind"] == "xp"], [200])
        path.rmdir()
        previous.replace(path)
        cursor = after(self.read())
        self.send(2, xp=200)
        self.assertEqual(after(self.read()), cursor)
        self.disconnect()
        self.assertEqual(self.terminal("events")["events"], events)
        self.check_restart(live, events)

    def test_failed_flush_cannot_reveal_older_history_or_overwrite_newer_evidence(self):
        path, previous = self.fail_scheduled_save()
        self.send(2, xp=200)
        self.disconnect()
        self.assertIn("STORAGE", self.query("watch_exile { include_history:true }"))
        path.rmdir()
        previous.replace(path)
        self.assertIn("STORAGE", self.query("watch_exile { include_history:true }"))
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        self.send(1, name="New")
        self.check_restart(self.terminal("session"), self.terminal("events")["events"])

    def test_offline_snapshot_is_evidence_not_a_lease(self):
        with self.connect() as wf:
            self.assertIn("WARFRAME", attach(wf))
            self.send(1)
            self.send(2, at=61000, xp=200, gold=10, life=0)
            live = self.terminal("session")
            events = self.terminal("events")["events"]
            self.assertIn("progress", live)
            self.disconnect()
            self.assertIn("WARFRAME", self.query("read_session {game:WARFRAME}"))
            self.assertNotIn("latest {", self.read())
            for restart in (False, True):
                if restart:
                    self.stop()
                    self.start()
                saved = self.terminal("session")
                self.assertTrue(saved["historical"])
                self.assertFalse(saved["connected"])
                self.assertNotIn("progress", saved)
                self.assertNotIn("identity", saved)
                self.assertEqual(saved["observed_ms"], 61000)
                self.assertEqual(saved["snapshot"], live["snapshot"])
                batch = self.terminal("events")
                self.assertTrue(batch["historical"])
                self.assertFalse(batch["connected"])
                self.assertEqual(batch["observed_ms"], 61000)
                self.assertEqual(batch["events"], events)
                for feed, label in (("events", b"Offline events"), ("session", b"Offline observation")):
                    text = subprocess.check_output([n.client, "--socket", self.path, "poe2", feed], timeout=3)
                    self.assertIn(label, text)
                    self.assertNotIn(b"XP/hour", text)
        path = self.root / "poe2" / "session.pb"
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        waiting = self.terminal("session")
        self.assertTrue(waiting["connected"])
        self.assertFalse(waiting["historical"])
        self.assertNotIn("snapshot", waiting)
        self.send(1, name="Two")
        self.send(2, name="Three")
        self.disconnect()
        saved = self.terminal("session")
        self.assertEqual(saved["snapshot"]["player"]["name"], "Three")
        latest = self.terminal("events")["events"]
        self.assertEqual({row["sequence"] for row in latest}, {2})
        self.assertNotIn("Two", json.dumps(latest))

    def test_history_records_failures_and_validates_origin(self):
        from pathlib import Path
        pid = os.getpid()
        start = int(Path("/proc/self/stat").read_text().rsplit(")", 1)[1].split()[19])
        def report(ticks):
            return self.query(f'''observe_exile {{sequence:1 observed_ms:555 error:"sample unavailable"
                process {{pid:{pid} started:{ticks} executable:"/game" image_base:65536}}}}''', self.player)
        self.assertIn("CONFLICT", report(start + 1))
        self.assertIn("receipt", report(start))
        self.stop()
        self.start()
        saved = self.terminal("session")
        self.assertTrue(saved["historical"])
        self.assertNotIn("snapshot", saved)
        self.assertEqual(saved["error"], "sample unavailable")
        self.assertEqual(saved["process"], dict(pid=pid, started=start, executable="/game", image_base=65536))

    def test_unreadable_history_is_not_an_empty_session_or_a_live_failure(self):
        self.disconnect()
        self.assertFalse(self.terminal("session")["historical"])
        path = self.root / "poe2" / "session.pb"
        path.parent.mkdir(exist_ok=True)
        for damaged in (b"", b"not a session"):
            path.write_bytes(damaged)
            self.assertIn("STORAGE", self.query("watch_exile { include_history:true }"))
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        self.send(1)
        self.assertTrue(self.terminal("session")["connected"])
        self.disconnect()
        self.assertTrue(self.terminal("session")["historical"])


    def test_human_session_keeps_observed_context_offline(self):
        extra = ('panels {name:"inventory" visible:true} panels {name:"stash" visible:false} '
                 'panels {name:"market"} entities {tree:65536 area:1 count:1 '
                 'unique {id:1 address:70000 name:"Unique" life:2}}')
        self.send(1, life=0, profession="Monk", extra=extra)
        for offline in (False, True):
            if offline:
                self.disconnect()
            output = subprocess.check_output([n.client, "--socket", self.path, "poe2", "session"],
                                             text=True, timeout=3)
            self.assertEqual("Offline observation:" in output, offline)
            for label in ("Class: Monk", "Life: 0", "In town: yes", "Observed account: a",
                          "Observed league: Test", "Party members: 0", "Nearby entities: 1",
                          "Unique monsters: 1", "inventory: open", "stash: closed", "market: unknown"):
                self.assertIn(label, output)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
