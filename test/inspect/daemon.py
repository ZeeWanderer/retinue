"""Inspect uses the same isolated service as the terminal and producer."""
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

binary = sys.argv.pop(1)
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "daemon"))
import notifications as n
from foundry import attach, observe
from exile import sample
from player import payload


class Inspect(n.Harness, unittest.TestCase):
    def invoke(self, *words):
        return subprocess.run([binary, "daemon", *words], env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path),
                              capture_output=True, timeout=5, text=True, check=True).stdout

    def watch_player(self, *options, limit=2):
        task = subprocess.Popen([binary, "daemon", "subscribe", "player", "--limit", str(limit), *options],
                                env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path), stdout=subprocess.PIPE)
        self.addCleanup(task.stdout.close)
        self.addCleanup(task.wait, 3)
        self.addCleanup(task.terminate)
        initial = json.loads(n.line(task.stdout))["data"]
        self.assertEqual(initial["kind"], "initial")
        return task, initial["message"]

    def last_update(self, task, count=2):
        output, _ = task.communicate(timeout=5)
        self.assertEqual(task.returncode, 0)
        event, summary = map(json.loads, output.splitlines())
        self.assertEqual(event["data"]["kind"], "update")
        self.assertEqual(summary["record"], "summary")
        self.assertEqual(summary["data"]["events"], count)
        return event["data"]["message"]

    def test_player_revision_without_inventory_export(self):
        owner = self.connect()
        attach(owner)
        observe(owner, 1, [("Private", 5)])
        task, initial = self.watch_player(limit=3)
        self.assertEqual(set(initial), {"epoch", "revision", "updated_at", "source"})
        self.assertEqual(initial["source"], "inventory")
        self.assertGreater(initial["updated_at"], 0)
        aux = json.dumps(json.dumps({"collector": {"debug_output_lines_observed": 0}}))
        self.query('report_health { build:"test" player_sources:' + aux + ' }', owner)
        changed = json.loads(n.line(task.stdout))["data"]["message"]
        self.assertEqual(set(changed), set(initial))
        self.assertEqual(changed["source"], "collector")
        self.assertEqual(changed["revision"], initial["revision"] + 1)
        observe(owner, 2, [("Private", 6)])
        final = self.last_update(task, 3)
        self.assertEqual(set(final), set(initial))
        self.assertEqual(final["source"], "inventory")
        self.assertEqual(final["revision"], changed["revision"] + 1)
        self.assertEqual(initial["epoch"], final["epoch"])
        first, summary = map(json.loads, self.invoke("subscribe", "player", "--view", "metadata",
                                                     "--seconds", ".2").splitlines())
        self.assertEqual(first["data"]["message"], final)
        self.assertEqual(summary["data"]["events"], 1)

    def test_player_hud_only_follows_game_and_collector(self):
        owner = self.connect()
        attach(owner)
        sources = {"game": {"pid": 42, "phase": "orbiter", "private": True},
                   "collector": {"debug_output_active": False, "debug_output_lines_observed": 0, "extra": 1},
                   "account": {"archimedea_seed": 17}}

        def report():
            aux = json.dumps(json.dumps(sources))
            self.query('report_health { build:"test" player_sources:' + aux + ' }', owner)

        report()
        task, initial = self.watch_player("--view", "hud")
        hud = {"game": {"pid": 42, "phase": "orbiter"},
               "collector": {"debug_output_active": False, "debug_output_lines_observed": 0}}
        self.assertEqual(initial["data"], hud)
        observe(owner, 1, [("Private", 5)])
        sources["account"]["archimedea_seed"] = 18
        report()
        sources["collector"]["debug_output_lines_observed"] = 9
        report()
        update = self.last_update(task)
        self.assertEqual(update["source"], "collector")
        self.assertEqual(update["revision"], initial["revision"] + 3)
        hud["collector"]["debug_output_lines_observed"] = 9
        self.assertEqual(update["data"], hud)

    def test_player_full_uses_supplied_revision_and_sanitized_sources(self):
        owner = self.connect()
        attach(owner)
        aux = json.dumps(json.dumps({"game": {"running": True, "pid": 23, "token": "secret"}}))
        self.query('report_health { build:"test" player_sources:' + aux + ' }', owner)
        task, initial = self.watch_player("--view", "full")
        self.assertEqual(initial["data"], {"game": {"running": True, "pid": 23}})
        http = payload({"raw": {"Field": 1, "password": "secret"}, "sync": "abc"})
        native = payload({"fields": {"Field": 2}, "sync": "abc"})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}" native_source:"{native}"
        }}''', owner))
        update = self.last_update(task)
        self.assertEqual(update["source"], "inventory")
        self.assertEqual(update["revision"], initial["revision"] + 1)
        self.assertEqual(update["data"]["inventory_http"]["raw"], {"Field": 1})
        self.assertEqual(update["data"]["inventory"]["raw"], {"Field": 2})
        self.assertNotIn("secret", json.dumps(update))
        owner.close()
        self.assertIn("dataset_page", self.query('read_dataset { dataset:"player" fields:"live" }'))
        self.stop()
        self.start()
        first, _ = map(json.loads, self.invoke("subscribe", "player", "--view", "full", "--limit", "1").splitlines())
        restored = first["data"]["message"]
        self.assertEqual(restored["source"], "restore")
        self.assertFalse(restored["data"]["game"]["running"])
        self.assertEqual(restored["data"]["inventory"], update["data"]["inventory"])

    def test_status_game_and_projection(self):
        root = json.loads(self.invoke("status"))["response"]
        self.assertFalse(root["games"])
        owner = self.connect()
        attach(owner)
        observe(owner, 1, [("Alloy", 2)])
        self.assertTrue(json.loads(self.invoke("get", "session"))["response"]["connected"])
        self.assertFalse(json.loads(self.invoke("get", "session", "--game", "poe2"))["response"]["connected"])
        data = json.loads(self.invoke("get", "inventory"))["response"]
        cli = subprocess.check_output([n.client, "--socket", self.path, "--json", "warframe", "query", "inventory"],
                                      timeout=3)
        self.assertEqual(data, json.loads(cli))
        self.assertEqual(data["rows"], [{"item": "Alloy", "owned": 2}])
        self.assertEqual(json.loads(self.invoke("status"))["response"]["games"], ["warframe"])

    def test_poe2_feeds_share_terminal_payloads(self):
        owner = self.connect()
        attach(owner, game="POE2")
        self.assertIn("receipt", self.query(sample(1), owner))
        for feed in ("events", "session"):
            first, summary = map(json.loads, self.invoke("subscribe", feed, "--game", "poe2",
                                                        "--limit", "1").splitlines())
            message = first["data"]["message"]
            self.assertGreater(message.pop("epoch"), 0)
            self.assertGreater(message.pop("revision"), 0)
            data = subprocess.check_output([n.client, "--json", "--socket", self.path, "poe2", feed], timeout=3)
            self.assertEqual(message, json.loads(data))
            self.assertEqual(summary["data"]["events"], 1)
        self.stop()
        self.start()
        for feed in ("session", "events"):
            first, summary = map(json.loads, self.invoke("subscribe", feed, "--game", "poe2",
                                                        "--limit", "1").splitlines())
            message = first["data"]["message"]
            self.assertTrue(message["historical"])
            self.assertFalse(message["connected"])
            self.assertEqual(message["observed_ms"], 1000)
            self.assertEqual(summary["data"]["events"], 1)

    def test_history_is_separate_from_open_incidents(self):
        owner = self.connect()
        attach(owner)
        for value in ("false", "true"):
            report = 'report_health {build:"a" checks {name:"sample" passed:' + value + '}}'
            self.assertIn("receipt", self.query(report, owner))
        self.assertFalse(json.loads(self.invoke("get", "incidents"))["response"]["issues"])
        history = json.loads(self.invoke("get", "incident-history"))["response"]["rows"]
        self.assertEqual([(row["name"], row["resolved"]) for row in history], [("sample", True)])
        poe = self.connect()
        attach(poe, game="POE2")
        for value in ("false", "true"):
            report = 'report_health {build:"a" checks {name:"other" passed:' + value + '}}'
            self.assertIn("receipt", self.query(report, poe))
        history = json.loads(self.invoke("get", "incident-history", "--game", "poe2"))["response"]["issues"]
        self.assertEqual([(row["name"], row["resolved"]) for row in history], [("other", True)])

    def test_limit_and_deadline(self):
        task = subprocess.Popen([binary, "daemon", "subscribe", "notifications", "--limit", "2"],
                                env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path), stdout=subprocess.PIPE)
        try:
            self.assertEqual(json.loads(n.line(task.stdout))["data"]["kind"], "initial")
            self.call("session")
            output, _ = task.communicate(timeout=3)
            update, summary = map(json.loads, output.splitlines())
            self.assertEqual(update["data"]["message"]["fissures"]["mode"], "session")
            self.assertEqual(summary["data"]["events"], 2)
            self.assertEqual(task.returncode, 0)
        finally:
            if task.poll() is None:
                task.kill()
                task.wait()
            task.stdout.close()
        first, summary = map(json.loads, self.invoke("subscribe", "notifications", "--seconds", ".15").splitlines())
        self.assertEqual(first["record"], "event")
        self.assertEqual(summary["record"], "summary")
        self.assertEqual(summary["data"]["events"], 1)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
