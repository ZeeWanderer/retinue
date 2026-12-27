"""Run public world reads and alert lifetimes against an isolated HTTP origin."""
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import threading
import time
import unittest
import sys

if __name__ == "__main__":
    # The shared daemon harness consumes the three program paths.
    cases = sys.argv[4:]
    del sys.argv[4:]

import notifications as n


def mission(identity, hard=True, code="SolNode1"):
    return {"_id": {"$oid": identity}, "Node": code, "MissionType": "MT_INTEL",
            "Modifier": "VoidT5", "Hard": hard,
            "Expiry": {"$date": {"$numberLong": "2180000000000"}}}


class Provider(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.path == "/worldState.php":
            self.server.world_reads += 1
            self.server.entered.set()
            self.server.release.wait(8)
            value = self.server.world
        elif self.path == "/solNodes.json":
            self.server.node_reads += 1
            value = self.server.labels.get(self.path, {"SolNode1": {"value": "Pago (Kuva Fortress)", "type": "Spy"}})
        elif self.path.endswith(".json") or self.path == "/traderInventory.php":
            self.server.lookups.append(self.path)
            value = self.server.labels.get(self.path, {})
        else:
            self.send_error(404)
            return
        data = json.dumps(value).encode()
        if getattr(self.server, "down", False):
            self.send_error(503)
            return
        self.send_response(200)
        self.send_header("Cache-Control", f"public, max-age={self.server.max_age}")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass


class WorldHarness(n.Harness, unittest.TestCase):
    def setUp(self):
        self.feed = ThreadingHTTPServer(("127.0.0.1", 0), Provider)
        self.feed.world_reads = self.feed.node_reads = 0
        self.feed.labels, self.feed.lookups = {}, []
        self.feed.max_age = 1
        self.feed.world = {"ActiveMissions": [mission("initial")]}
        self.feed.entered = threading.Event()
        self.feed.release = threading.Event()
        self.feed.release.set()
        worker = threading.Thread(target=self.feed.serve_forever, args=(0.02,), daemon=True)
        worker.start()
        self.addCleanup(self.feed.server_close)
        self.addCleanup(self.feed.shutdown)
        self.addCleanup(self.feed.release.set)
        super().setUp()

    def start(self):
        self.record = self.root / "sent"
        self.source = f"http://127.0.0.1:{self.feed.server_port}" + getattr(self, "mirror", "")
        helper = self.root / "notify-send"
        shutil.copyfile(Path(__file__).with_name("notify_fixture.py"), helper)
        helper.chmod(0o700)
        env = dict(os.environ, RETINUE_WARFRAME_FEED=self.source, NOTIFICATION_RECORD=str(self.record),
                   PATH=str(self.root)+os.pathsep+os.environ["PATH"], NO_PROXY="127.0.0.1")
        self.server = n.start_daemon(self.root, env=env)

    def attach(self):
        peer = self.connect()
        peer.sendall(n.encode("attach_desktop {}"))
        self.assertIn("desktop_lease", n.receive(peer))
        return peer

    def snapshot(self):
        result = subprocess.check_output([n.client, "--socket", self.path, "--json", "warframe", "fissures"], timeout=4)
        return json.loads(result)["fissures"]

    def sent(self):
        return [json.loads(line)[-1] for line in self.record.read_text().splitlines()] if self.record.exists() else []

    def until(self, predicate):
        deadline = time.monotonic()+5
        while not predicate():
            if time.monotonic() > deadline:
                self.fail(f"timeout: reads={self.feed.world_reads}, messages={self.sent()}")
            time.sleep(.02)

    def read_table(self, dataset, *params):
        command = [n.client, "--socket", self.path, "--json", "warframe", "query", dataset, *params]
        return json.loads(subprocess.check_output(command, timeout=4))


class World(WorldHarness):
    def test_joined_requests_do_not_block_cli_or_lose_another_subscriber(self):
        self.feed.release.clear()
        a, b = self.connect(), self.connect()
        for peer in (a, b):
            peer.sendall(n.encode("watch_fissures {}"))
        self.assertTrue(self.feed.entered.wait(3))
        self.assertEqual(self.call("session"), "Fissure notifications: session")
        self.assertEqual(self.call(), "Fissure notifications: session")
        a.close()
        self.feed.release.set()
        self.assertIn("Pago (Kuva Fortress)", n.receive(b))
        rows = self.snapshot()
        self.assertEqual([(r["id"], r["tier"], r["mission"]) for r in rows], [("initial", "Requiem", "Spy")])
        table = subprocess.check_output([n.client, "--socket", self.path, "warframe", "fissures"], timeout=3)
        self.assertIn(b"Steel Path", table)
        self.assertEqual((self.feed.world_reads, self.feed.node_reads), (1, 1))
        self.assertFalse(self.sent())

    def test_explicit_world_refresh_shares_a_poll_and_obeys_failure_backoff(self):
        self.feed.max_age = 60
        baseline = self.snapshot()
        page = json.loads(subprocess.check_output(
            [n.client, "--socket", self.path, "--json", "warframe", "query", "fissures"], timeout=3))
        self.assertEqual(baseline[0]["id"], "initial")
        watch = self.connect()
        watch.sendall(n.encode("watch_fissures { applied { epoch:%d revision:%d } }" %
                               (page["epoch"], page["revision"])))
        self.feed.world = {"ActiveMissions": [mission("revised")]}
        self.feed.entered.clear()
        self.feed.release.clear()
        request = "refresh_knowledge {source:KNOWLEDGE_WORLD}"
        first, second = self.connect(), self.connect()
        first.sendall(n.encode(request))
        self.assertTrue(self.feed.entered.wait(3))
        second.sendall(n.encode(request))
        self.assertIn("service_status", self.query("read_service {}"))
        first.close()
        self.feed.release.set()
        self.assertIn("KNOWLEDGE_WORLD", n.receive(second))
        self.assertIn("revised", n.receive(watch))
        self.assertEqual(self.snapshot()[0]["id"], "revised")
        self.assertEqual((self.feed.world_reads, self.feed.node_reads), (2, 1))
        self.feed.world = {}
        for _ in range(2):
            self.assertIn("PROVIDER", self.query(request))
        self.assertEqual(self.feed.world_reads, 3)

    def test_circuit_rotation_and_public_source_paths_share_one_response(self):
        self.feed.max_age = 60
        fixture = Path(__file__).resolve().parents[1] / "fixtures/circuit_schedule.json"
        self.feed.world.update(json.loads(fixture.read_text()))
        weeks = self.feed.world["EndlessXpSchedule"]
        boundary = int(time.time() * 1000) + 86400000
        for i, week in enumerate(weeks):
            for name, offset in (("Activation", i - 1), ("Expiry", i)):
                week[name]["$date"]["$numberLong"] = str(boundary + offset * 604800000)
        self.feed.world["NewSection"] = [{"Items": [{"Price": 2}]}, {"Items": [{"Price": 17}]}]
        cli = [n.client, "--socket", self.path, "--json", "warframe"]

        def run(*words):
            return json.loads(subprocess.check_output([*cli, *words], timeout=4))

        first = run("circuit")
        self.assertEqual([r["name"] for r in first["rows"]], ["Normal", "Steel Path"])
        self.assertEqual(first["rows"][0]["choices"], ["Garuda", "Baruuk", "Hildryn"])
        self.assertLess(first["as_of_ms"], boundary)
        second = run("query", "circuit", "category=EXC_HARD", "--fields", "choices,choices.1")
        self.assertEqual(second["rows"], [{"choices": weeks[0]["CategoryChoices"][1]["Choices"],
                                           "choices.1": "Gammacor"}])
        self.assertEqual(run("circuit", "Garuda")["rows"][0]["name"], "Normal")
        token = (f'expected {{epoch:{first["epoch"]} revision:{first["revision"]}}} '
                 'dataset:"circuit" offset:1 limit:1 fields:"choices"')
        self.assertIn("INVALID", self.query("read_dataset {" + token + "}"))
        def continuation(at):
            return self.query("read_dataset {" + token + f' as_of_ms:{at}' + "}")

        self.assertIn("Angstrum", continuation(first["as_of_ms"]))
        self.assertIn("Angstrum", continuation(boundary - 1))
        self.assertIn("Lato", continuation(boundary))
        self.assertNotIn("Angstrum", continuation(boundary))
        raw = run("query", "world", "section=NewSection data.Items.0.Price>5", "--fields", "index,data")
        self.assertEqual(raw["rows"], [{"index": 1, "data": self.feed.world["NewSection"][1]}])
        self.assertEqual(run("query", "world", "section=Time", "--fields", "data")["rows"][0]["data"],
                         self.feed.world["Time"])
        self.assertEqual(self.snapshot()[0]["id"], "initial")
        self.assertEqual(self.feed.world_reads, 1)

    def test_world_sections_fail_independently(self):
        self.feed.world["EndlessXpSchedule"] = "broken"
        self.assertIn("PROVIDER", self.query('read_dataset { dataset:"circuit" }'))
        self.assertEqual(self.snapshot()[0]["id"], "initial")
        self.stop()
        self.feed.world = {"EndlessXpSchedule": [], "ActiveMissions": [{"Node": "incomplete"}]}
        self.start()
        self.assertIn("PROVIDER", self.query("watch_fissures {}"))
        self.assertIn("dataset_page", self.query('read_dataset { dataset:"circuit" }'))

    def test_time_filters_bind_the_first_page_clock(self):
        self.feed.max_age = 60
        self.feed.world["ActiveMissions"].append(mission("second"))
        base = [n.client, "--socket", self.path, "--json", "warframe", "query", "fissures"]

        def search(terms):
            return json.loads(subprocess.check_output(base + [terms, "--fields", "id"], timeout=4))

        instant = datetime.fromtimestamp(2180000000, tz=timezone(timedelta(hours=2))).isoformat()
        self.assertEqual(search("expiry_ms=" + instant)["total"], 2)
        self.assertEqual(search("expiry_ms>2180000000000")["total"], 0)
        for unit in ("ms", "s", "m", "h", "d", "w"):
            data = search(f"expiry_ms>now-10{unit} AND expiry_ms>now+1{unit}")
            self.assertEqual(data["total"], 2)
            self.assertGreater(data["as_of_ms"], 0)
        for bad in ("now+1", "now*", "now+1000000000000000d", "now-200000w",
                    "2026-13-01T01:00:00Z", "2026-01-01T12:00:00", "2026-02-30T00:00:00Z"):
            self.assertIn("INVALID", self.query('read_dataset {dataset:"fissures" filter:"expiry_ms=' + bad + '"}'), bad)

        first = search("expiry_ms>now")
        terms = ('dataset:"fissures" filter:"expiry_ms>now" limit:1 offset:1 '
                 f'expected {{epoch:{first["epoch"]} revision:{first["revision"]}}}')
        self.assertIn("INVALID", self.query("read_dataset {" + terms + "}"))
        point = f'as_of_ms: {first["as_of_ms"]}'
        self.assertIn(point, self.query("read_dataset {" + terms + " " + point + "}"))
        self.assertEqual(self.feed.world_reads, 1)

    def test_watch_removes_expired_missions_without_refreshing_a_fresh_feed(self):
        self.feed.max_age = 60
        expiring = mission("short")
        expiring["Expiry"]["$date"]["$numberLong"] = str(int(time.time()*1000)+1800)
        self.feed.world["ActiveMissions"].append(expiring)
        with subprocess.Popen([n.client, "--socket", self.path, "--json", "warframe", "fissures", "--watch"],
                              stdout=subprocess.PIPE) as watch:
            try:
                def ids():
                    return [f["id"] for f in json.loads(n.line(watch.stdout))["fissures"]]
                self.assertEqual(ids(), ["short", "initial"])
                self.assertEqual(ids(), ["initial"])
                self.assertEqual(self.feed.world_reads, 1)
            finally:
                watch.terminate()

    def test_calendar_transitions_are_local_and_do_not_invalidate_missions(self):
        self.feed.max_age = 60
        now = int(time.time()*1000)
        self.feed.world["SyndicateMissions"] = [dict(Tag="CetusSyndicate", Activation=now-1000)]
        self.feed.world["VoidTraders"] = [dict(Character="Trader", Node="SolNode1",
                                               Activation=now-5000, Expiry=now+1800)]
        events, missions, query = self.connect(), self.connect(), self.connect()
        events.sendall(n.encode("watch_calendar {}"))
        first = n.receive(events)
        for expected in ('"Trader"', '"active"', '"cetus"', '"day"', '"cambion"', '"fass"',
                         '"vallis"', '"earth"', '"Pago (Kuva Fortress)"'):
            self.assertIn(expected, first)
        missions.sendall(n.encode("watch_fissures {}"))
        current = n.receive(missions)
        query.sendall(n.encode('read_dataset { dataset:"events" filter:"kind:baro" }'))
        self.assertIn("Trader", n.receive(query))
        epoch = first.split("epoch: ")[1].splitlines()[0]
        rev = first.split("revision: ")[1].splitlines()[0]
        events.sendall(n.encode(f"watch_calendar {{ applied {{ epoch:{epoch} revision:{rev} }} }}"))
        self.assertNotIn("Trader", n.receive(events))
        missions.sendall(n.encode("watch_fissures {}"))
        self.assertEqual(current, n.receive(missions))
        self.assertEqual(self.feed.world_reads, 1)

    def test_calendar_tool_reuses_world_interest(self):
        self.feed.max_age = 60
        now = int(time.time()*1000)
        self.feed.world["VoidTraders"] = [dict(Character="Trader", Node="SolNode1",
                                                Activation=now-1000, Expiry=now+60000)]
        self.snapshot()
        cli = [n.client, "--socket", self.path, "warframe", "calendar"]
        page = json.loads(subprocess.check_output(cli + ["--json"], timeout=3))
        trader = next(row for row in page["calendar"] if row["name"] == "Trader")
        self.assertEqual(trader["phase"], "active")
        self.assertEqual(trader["node"], "Pago (Kuva Fortress)")
        self.assertIn(b"Trader", subprocess.check_output(cli, timeout=3))
        self.assertEqual(self.feed.world_reads, 1)

    def test_shared_calendar_windows_keep_stable_distinct_identities(self):
        window = dict(Activation=1700000000000, Expiry=2180000000000)
        self.feed.world["Conquests"] = [dict(window, Type=kind) for kind in ("CT_LAB", "CT_HEX")]
        self.feed.world["DailyDeals"] = [window, window]
        cli = [n.client, "--socket", self.path, "--json", "warframe", "calendar"]

        def rotations():
            entries = json.loads(subprocess.check_output(cli, timeout=3))["calendar"]
            self.assertEqual(len({r["id"] for r in entries}), len(entries))
            self.assertEqual(sum(r["name"] == "Daily Deal" for r in entries), 2)
            return {r["name"]: r["id"] for r in entries if r["name"].endswith("Archimedea")}

        first = rotations()
        self.assertEqual(set(first), {"Deep Archimedea", "Temporal Archimedea"})
        self.feed.world["Conquests"].reverse()
        self.stop()
        self.start()
        self.assertEqual(rotations(), first)

    def test_unknown_anchor_and_invalid_calendar_are_not_empty_missions(self):
        peer = self.connect()
        peer.sendall(n.encode('read_dataset { dataset:"cycles" }'))
        cycles = n.receive(peer)
        self.assertIn("Vallis", cycles)
        self.assertNotIn("Cetus", cycles)
        self.assertNotIn("Cambion", cycles)
        self.feed.world["VoidTraders"] = "bad data"
        self.stop()
        self.start()
        calendar = self.connect()
        calendar.sendall(n.encode("watch_calendar {}"))
        self.assertIn("PROVIDER", n.receive(calendar))
        self.assertEqual(self.snapshot()[0]["id"], "initial")

    def test_session_is_gui_only_and_withdraws_after_last_desktop(self):
        self.call("session")
        watch = self.connect()
        watch.sendall(n.encode("watch_notifications {}"))
        self.assertIn("SESSION", n.receive(watch))
        self.assertFalse(self.feed.entered.wait(.2))
        a, b = self.attach(), self.attach()
        self.assertEqual(self.snapshot()[0]["id"], "initial")
        a.close()
        self.assertFalse(self.sent())
        self.feed.world = {"ActiveMissions": [mission("initial"), mission("new"), mission("new")]}
        self.until(lambda: len(self.sent()) == 1)
        self.assertIn("New Steel Path Requiem fissure: Spy at Pago", self.sent()[0])
        self.assertEqual(self.feed.node_reads, 1)
        b.close()
        self.feed.entered.clear()
        self.assertFalse(self.feed.entered.wait(2.2))
        self.assertEqual(len(self.sent()), 1)

    def test_withdrawn_refresh_does_not_lose_labels_or_delay_next_request(self):
        self.feed.release.clear()
        abandoned = self.connect()
        abandoned.sendall(n.encode("watch_fissures {}"))
        self.assertTrue(self.feed.entered.wait(3))
        self.until(lambda: self.feed.node_reads == 1)
        abandoned.close()
        self.assertEqual(self.call(), "Fissure notifications: off")
        subscriber = self.connect()
        subscriber.sendall(n.encode("watch_fissures {}"))
        self.until(lambda: self.feed.world_reads == 2)
        self.feed.release.set()
        self.assertIn("Pago (Kuva Fortress)", n.receive(subscriber))
        self.assertEqual(self.feed.node_reads, 2)

    def test_imported_filters_and_reload_seed_without_repeating_alerts(self):
        self.stop()
        self.db.unlink()
        policy = {"fissures": {"mode": "persistent", "filters": [
            {"type": "neo"}, {"type": "requiem", "location": "kuva", "mode": "spy", "steelPath": "hard"}]}}
        source = self.root / "settings"
        source.write_text(json.dumps(policy))
        subprocess.run([n.daemon, "--import", self.root, "--notifications", source], check=True, capture_output=True)
        self.start()
        self.assertTrue(self.feed.entered.wait(3))
        self.snapshot()
        self.feed.world = {"ActiveMissions": [mission("initial"), mission("normal", False),
                                              mission("other", code="Unmapped"), mission("new")]}
        self.until(lambda: len(self.sent()) == 1)
        self.feed.entered.clear()
        self.server.send_signal(signal.SIGHUP)
        self.assertEqual(n.line(self.server.stdout), b"replaced")
        self.assertTrue(self.feed.entered.wait(3))
        self.assertEqual(len(self.snapshot()), 4)
        self.feed.world = {"ActiveMissions": [*self.feed.world["ActiveMissions"], mission("next")]}
        self.until(lambda: len(self.sent()) == 2)
        self.assertTrue(all("Pago" in message for message in self.sent()))

    def test_malformed_data_is_not_empty_and_abandoned_request_does_not_block_shutdown(self):
        self.feed.world = {"ActiveMissions": [{"Node": "incomplete"}]}
        peer = self.connect()
        peer.sendall(n.encode("watch_fissures {}"))
        self.assertIn("PROVIDER", n.receive(peer))
        self.stop()
        self.feed.entered.clear()
        self.feed.release.clear()
        self.start()
        self.call("persistent")
        self.assertTrue(self.feed.entered.wait(3))
        self.stop()


class WorldDatasets(WorldHarness):

    def test_announcements_calendar_and_missions_are_not_just_timed_windows(self):
        self.feed.max_age = 60
        now = int(time.time() * 1000)
        window = dict(Activation=now - 5000, Expiry=now + 50000)
        news = dict(Messages=[dict(LanguageCode="de", Message="Hallo"), dict(LanguageCode="en", Message="Hello")],
                    Prop="https://example.org/news", Priority=1)
        job = dict(missionType="MT_INTEL", node="SolNode1", modifierType="SORTIE_MODIFIER_HAZARD_FOG")
        self.feed.world.update(
            Events=[news], KnownCalendarSeasons=[dict(Season="CST_WINTER", **window, Days=[
                dict(day=1, events=[]), dict(day=3, events=[dict(reward="Forma")])])],
            Alerts=[dict(MissionInfo=dict(location="SolNode1", minEnemyLevel=10, maxEnemyLevel=15,
                                          faction="FC_GRINEER", missionType="MT_INTEL",
                                          missionReward=dict(credits=20000)), **window)],
            Sorties=[dict(Boss="SORTIE_BOSS_VOR", Variants=[job])], LiteSorties=[dict(Missions=[job])],
            VoidStorms=[dict(Node="SolNode1", ActiveMissionTier="VoidT4")],
            SyndicateMissions=[dict(Tag="CetusSyndicate", Nodes=["SolNode1"])],
            Invasions=[dict(Faction="FC_CORPUS", DefenderFaction="FC_GRINEER", Count=-120, Goal=4000,
                            AttackerReward=dict(credits=5000), Completed=False)],
            Conquests=[dict(Type="CT_LAB", Missions=[dict(missionType="MT_ALCHEMY",
                            difficulties=[dict(risks=["ShieldedFoes"])])], RandomSeed=-138,
                            Variables=["Hard"], **window)])
        news_row, = self.read_table("announcements", "Hello")["rows"]
        self.assertEqual((news_row["name"], news_row["link"], news_row["phase"]), ("Hello", news["Prop"], None))
        self.assertEqual(self.read_table("events", "kind=event")["total"], 0)
        day, = self.read_table("calendar", "day>=2 AND data.events.0.reward=Forma")["rows"]
        self.assertEqual((day["season"], day["phase"], day["events"][0]["reward"]), ("CST_WINTER", "active", "Forma"))
        alert, = self.read_table("alerts", "mission=Spy min_level>9 data.MissionInfo.missionReward.credits>5000")["rows"]
        self.assertEqual((alert["max_level"], alert["faction"], alert["node"], alert["reward"]["credits"]),
                         (15, "Grineer", "Pago (Kuva Fortress)", 20000))
        for name in ("sorties", "lite-sorties"):
            row, = self.read_table(name, "modifiers~Fog")["rows"]
            self.assertEqual(row["stages"], "Spy @ Pago (Kuva Fortress)")
        self.assertEqual(self.read_table("voidstorms", "tier=Axi")["total"], 1)
        self.assertEqual(self.read_table("syndicate-missions", "node~Fortress")["total"], 1)
        invasion, = self.read_table("invasions", "attacker=Corpus count<0")["rows"]
        self.assertEqual((invasion["defender"], invasion["attacker_reward"]["credits"]), ("Grineer", 5000))
        row, = self.read_table("archimedea", "data.Missions.0.difficulties.0.risks.0=ShieldedFoes")["rows"]
        self.assertEqual((row["name"], row["stages"], row["seed"]), ("Deep Archimedea", "Alchemy", -138))
        self.assertEqual((self.feed.world_reads, self.feed.node_reads), (1, 1))

    def test_vendor_windows_are_not_inventory_and_currencies_are_distinct(self):
        self.feed.max_age = 60
        self.feed.world.update(
            VoidTraders=[dict(Character="Trader", Node="SolNode1")],
            PrimeVaultTraders=[dict(Manifest=[dict(ItemType="/Items/Part", PrimePrice=6)],
                                    EvergreenManifest=[dict(ItemType="/Items/Part", RegularPrice=1)],
                                    PrimeLegendsManifest=[dict(ItemType="/Items/Pack", PrimePrice=3)])],
            DailyDeals=[dict(StoreItem="/Items/EnergyCell", SalePrice=1, OriginalPrice=5, Discount=80,
                             AmountTotal=120, AmountSold=44)],
            FlashSales=[dict(TypeName="/Items/Weapon", PremiumOverride=10)])
        self.assertIsNone(self.read_table("baro")["rows"][0]["items"])
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"baro-items"}'))
        self.assertEqual(self.read_table("prime-vault")["rows"][0]["items"], 3)
        rows = self.read_table("prime-vault-items", "--fields", "id,name,stock,aya,regal_aya,credits,ducats")["rows"]
        self.assertEqual(len(set(r["id"] for r in rows)), 3)
        self.assertEqual([(r["stock"], r["aya"], r["regal_aya"]) for r in rows],
                         [("rotation", None, 6), ("evergreen", 1, None), ("legends", None, 3)])
        self.assertTrue(all(r["credits"] is None and r["ducats"] is None for r in rows))
        deal, = self.read_table("daily-deals", "discount>50")["rows"]
        self.assertEqual((deal["name"], deal["sold"], deal["total"]), ("Energy Cell", 44, 120))
        self.assertEqual(self.read_table("flash-sales", "sale_price=10")["total"], 1)
        self.feed.world["VoidTraders"][0]["Inventory"] = []
        self.assertIn("KNOWLEDGE_WORLD", self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}"))
        self.assertEqual(self.read_table("baro-items")["total"], 0)
        self.feed.world["VoidTraders"][0]["Inventory"].append(dict(ItemType="Mod", RegularPrice=400, PrimePrice=15))
        self.assertIn("KNOWLEDGE_WORLD", self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}"))
        mod, = self.read_table("baro-items", "ducats>12")["rows"]
        self.assertEqual((mod["credits"], mod["aya"], mod["regal_aya"]), (400, None, None))

    def test_teshin_has_an_independent_weekly_clock_even_with_no_network(self):
        self.feed.world = {}
        table = self.read_table("teshin")
        week, = [r for r in table["rows"] if r["availability"] == "weekly"]
        self.assertEqual(table["total"], 20)
        self.assertEqual(week["expiry_ms"] - week["starts_ms"], 604800000)
        self.assertLessEqual(week["starts_ms"], table["as_of_ms"])
        self.assertLess(table["as_of_ms"], week["expiry_ms"])
        self.assertEqual(self.read_table("teshin", "cost=20 availability=evergreen")["total"], 2)
        self.assertEqual((self.feed.world_reads, self.feed.node_reads), (0, 0))

    def test_other_world_sections_keep_values_instead_of_dropping_unrecognized_fields(self):
        self.feed.max_age = 60
        groups = {"construction-projects": "ConstructionProjects", "global-upgrades": "GlobalUpgrades",
                  "descents": "Descents", "experiment-recommended": "ExperimentRecommended",
                  "featured-guilds": "FeaturedGuilds", "hub-events": "HubEvents", "goals": "Goals",
                  "node-overrides": "NodeOverrides", "persistent-enemies": "PersistentEnemies",
                  "pvp-active-tournaments": "PVPActiveTournaments", "pvp-alternative-modes": "PVPAlternativeModes",
                  "pvp-challenges": "PVPChallengeInstances", "sku-sales": "SkuSales", "twitch-promos": "TwitchPromos"}
        objects = {"in-game-market": "InGameMarket", "library": "LibraryInfo", "season-info": "SeasonInfo",
                   "prime-access": "PrimeAccessAvailability", "arbitration": "Arbitration"}
        for name, key in groups.items():
            self.feed.world[key] = [dict(Name=name, FutureField=4)]
        for name, key in objects.items():
            self.feed.world[key] = dict(Name=name, FutureField=4)
        self.feed.world.update(Version=42, PrimeTokenAvailability=False, ProjectPct=[0.75, 0.12],
                               PrimeVaultAvailabilities=[True, False])
        for name in groups | objects:
            row, = self.read_table(name, "data.FutureField>2", "--fields", "name,data.FutureField")["rows"]
            self.assertEqual(row, {"name": name, "data.FutureField": 4})
        for name, value in [("meta", 42), ("prime-token", False), ("prime-vault-availabilities", True),
                            ("project-pct", 0.75)]:
            self.assertEqual(self.read_table(name)["rows"][0]["details"], value)
        self.assertEqual(self.feed.world_reads, 1)

    def test_watch_independent_specs_changes_and_failure_recovery(self):
        self.feed.max_age = 60
        command = [n.client, "--socket", self.path, "--json", "warframe", "watch", "--interval", "1",
                   "fissures:hard=true", "fissures:hard=false", "cycles:id=earth", "fissures:hard=true"]

        def refresh(*missions):
            self.feed.world["ActiveMissions"] = list(missions)
            self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}")

        with subprocess.Popen(command, stdout=subprocess.PIPE) as watch:
            try:
                def next_specs():
                    return json.loads(n.line(watch.stdout))["specs"]

                initial = next_specs()
                self.assertEqual([s["index"] for s in initial], [0, 1, 2, 3])
                self.assertTrue(all(s["initial"] for s in initial))
                self.assertEqual([s["added"] for s in initial], [["initial"], [], ["earth"], ["initial"]])
                self.assertEqual(self.feed.world_reads, 1)
                refresh(mission("other", False), mission("initial", code="SolNode2"))
                changes = next_specs()
                self.assertEqual([s["index"] for s in changes], [0, 1, 3])
                self.assertEqual(changes[0]["changed"], ["initial"])
                self.assertEqual(changes[0]["previous"]["rows"][0]["code"], "SolNode1")
                self.assertEqual(changes[1]["added"], ["other"])
                self.feed.max_age = 1
                refresh({"Node": "bad"})
                failed = next_specs()
                self.assertEqual([s["index"] for s in failed], [0, 1, 3])
                self.assertTrue(all("error" in s and "removed" not in s for s in failed))
                self.feed.world["ActiveMissions"] = [mission("initial", code="SolNode2")]
                restored = next_specs()
                self.assertTrue(all(s["recovered"] and not s["initial"] for s in restored))
                self.assertEqual(restored[0]["changed"], [])
                self.assertEqual(restored[1]["removed"], ["other"])
                self.assertEqual(restored[1]["previous"]["rows"][0]["id"], "other")
            finally:
                watch.terminate()

    def test_watch_rechecks_clock_with_no_network_and_stops_on_closed_pipe(self):
        self.feed.max_age = 60
        now = int(time.time() * 1000)
        self.feed.world["VoidTraders"] = [dict(_id={"$oid": "visit"}, Activation=now - 100, Expiry=now + 1800)]
        command = [n.client, "--socket", self.path, "--json", "warframe", "watch",
                   "baro:expiry_ms>now", "baro", "--fields", "phase", "--interval", "1"]
        with subprocess.Popen(command, stdout=subprocess.PIPE) as watch:
            try:
                before = json.loads(n.line(watch.stdout))["specs"]
                self.assertEqual(before[0]["rows"], [dict(id="visit", phase="active")])
                after = json.loads(n.line(watch.stdout))["specs"]
                self.assertEqual(after[0]["removed"], ["visit"])
                self.assertEqual(after[1]["changed"], ["visit"])
                self.assertEqual(after[1]["rows"], [dict(id="visit", phase="expired")])
                self.assertEqual(self.feed.world_reads, 1)
                watch.stdout.close()
                self.assertEqual(watch.wait(timeout=3), 0)
            finally:
                if watch.poll() is None:
                    watch.terminate()

    def test_watch_preflights_scope_and_refuses_partial_snapshots(self):
        self.feed.max_age = 60
        base = [n.client, "--socket", self.path]
        args = ["warframe", "watch", "--once"]
        for specs in [("fissures", "player"), ("unknown",), ("alerts", "--fields", "missing"),
                      ("cycles", "--interval", "0")]:
            bad = subprocess.run([*base, *args, *specs], timeout=4, capture_output=True)
            self.assertNotEqual(bad.returncode, 0)
        self.assertEqual(self.feed.world_reads, 0)
        self.feed.world["News"] = list(range(5001))
        data = subprocess.run([*base, "--json", *args, "world:section=News", "fissures"], timeout=6, capture_output=True)
        self.assertEqual(data.returncode, 1)
        first, second = json.loads(data.stdout)["specs"]
        self.assertIn("5000", first["error"])
        self.assertNotIn("rows", first)
        self.assertEqual(second["added"], ["initial"])
        text = subprocess.check_output([*base, *args, "fissures:mission=Spy"], timeout=4)
        self.assertIn(b"fissures (mission=Spy)", text)
        self.assertIn(b"Pago", text)
        self.assertEqual(self.feed.world_reads, 1)

    def test_watch_always_and_projected_changes(self):
        self.feed.max_age = 60
        command = [n.client, "--socket", self.path, "--json", "warframe", "watch", "fissures",
                   "--fields", "tier", "--interval", "1", "--always"]
        with subprocess.Popen(command, stdout=subprocess.PIPE) as watch:
            try:
                first, = json.loads(n.line(watch.stdout))["specs"]
                self.feed.world["ActiveMissions"][0]["Node"] = "NewNode"
                self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}")
                second, = json.loads(n.line(watch.stdout))["specs"]
                self.assertNotEqual(first["revision"], second["revision"])
                self.assertEqual(first["rows"], second["rows"])
                self.assertFalse(second["initial"])
                self.assertEqual((second["added"], second["removed"], second["changed"]), ([], [], []))
            finally:
                watch.terminate()

    def test_loadout_waiting_for_world_cannot_follow_a_change_of_player(self):
        from foundry import attach

        self.feed.max_age = 60
        self.feed.world["Conquests"] = [dict(Type="CT_LAB", RandomSeed=100)]
        self.feed.release.clear()
        owner = self.connect()
        self.assertIn("game_lease", attach(owner))
        self.assertIn("receipt", self.query('observe_rotation {build:"' + "a" * 64 + '" seed:23}', owner))
        private = self.connect()
        private.sendall(n.encode('read_dataset {dataset:"archimedea-loadouts"}'))
        self.assertTrue(self.feed.entered.wait(3))
        owner.close()
        self.until(lambda: "EXPIRED" in self.query("read_rotation {}"))
        self.feed.release.set()
        self.assertIn("CONFLICT", n.receive(private))
        self.assertIn("CT_LAB", self.query('read_dataset {dataset:"archimedea"}'))
        self.assertIn("missing_inventory", self.query('read_dataset {dataset:"archimedea-loadouts"}'))
        self.assertEqual(self.feed.world_reads, 1)

    def test_last_good_world_survives_restart_but_never_impersonates_a_live_feed(self):
        self.feed.max_age = 60
        self.feed.world["ActiveMissions"].append(mission("second"))
        self.feed.world["Conquests"] = [dict(Type="CT_LAB", RandomSeed=100)]
        start = int(time.time() * 1000)
        first = self.read_table("fissures", "--limit", "1")
        self.assertNotIn("stale_observed_ms", first)
        self.feed.down = True
        refresh = "refresh_knowledge {source:KNOWLEDGE_WORLD}"
        self.assertIn("PROVIDER", self.query(refresh))
        stale = self.read_table("fissures")
        stamp = stale["stale_observed_ms"]
        self.assertLessEqual(start, stamp)
        self.assertLessEqual(stamp, int(time.time() * 1000))
        self.assertNotEqual(first["revision"], stale["revision"])
        self.assertIn("CONFLICT", self.query(
            'read_dataset {dataset:"fissures" offset:1 limit:1 expected {epoch:%d revision:%d}}' %
            (first["epoch"], first["revision"])))
        self.assertIn("PROVIDER", self.query(refresh))
        self.assertEqual(self.feed.world_reads, 2)
        self.stop()
        self.start()
        recovered = self.read_table("fissures")
        self.assertEqual(recovered["rows"], stale["rows"])
        self.assertEqual(recovered["rows"][0]["node"], "Pago (Kuva Fortress)")
        for dataset in ["cycles", "archimedea", "archimedea-loadouts", "world"]:
            self.assertEqual(self.read_table(dataset)["stale_observed_ms"], stamp)
        for op in ["watch_fissures {}", "watch_calendar {}", refresh]:
            self.assertIn("PROVIDER", self.query(op))
        args = [n.client, "--socket", self.path]
        text = subprocess.check_output([*args, "warframe", "query", "fissures"], timeout=4)
        self.assertIn(b"Stale data", text)
        watch = subprocess.run([*args, "--json", "warframe", "watch", "--once", "fissures"],
                               timeout=4, capture_output=True)
        self.assertEqual(watch.returncode, 1)
        diff, = json.loads(watch.stdout)["specs"]
        self.assertIn("stale", diff["error"])
        self.assertNotIn("added", diff)
        self.assertEqual(self.feed.world_reads, 3)
        self.stop()
        self.feed.down = False
        self.feed.world["ActiveMissions"] = []
        self.start()
        latest = self.read_table("fissures")
        self.assertNotIn("stale_observed_ms", latest)
        self.assertEqual(latest["rows"], [])

    def test_invalid_world_does_not_displace_good_data_and_corrupt_archives_are_not_read(self):
        self.feed.max_age = 60
        self.read_table("fissures")
        self.feed.world["ActiveMissions"] = [dict(Node="broken")]
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}"))
        self.stop()
        self.feed.down = True
        self.start()
        self.assertEqual(self.read_table("fissures")["rows"][0]["id"], "initial")
        self.stop()
        saved, = self.root.rglob("world-*")
        saved.write_bytes(saved.read_bytes().replace(b"initial", b"altered"))
        self.start()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"fissures"}'))

    def test_world_cache_is_scoped_to_the_provider(self):
        self.read_table("fissures")
        self.stop()
        self.mirror = "/different"
        self.start()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"world"}'))

    def test_archimedea_risks_and_descriptions_do_not_depend_on_order_or_unique_labels(self):
        self.feed.max_age = 60
        self.feed.labels = {
            "/languages.json": {
                "HostileSecurity": {"value": "Eroding Senses", "desc": "Collect glyphs."},
                "ShieldedFoes": {"value": "Bolstered Belligerents"},
                "QUICKSAND": {"value": "Slow Ground", "desc": "Avoid the sand."},
                "SlowA": {"value": "Slow", "desc": "Move slower."},
                "SlowB": {"value": "Slow", "desc": "Aim slower."}},
            "/factionsData.json": {"FC_MITW": {"value": "The Murmur"}}}
        levels = [dict(type="CD_HARD", risks=["Quicksand", "ShieldedFoes", "NewRisk"]),
                  dict(type="CD_NORMAL", risks=["ShieldedFoes"], deviation="HostileSecurity")]
        stage = dict(faction="FC_MITW", missionType="MT_ARTIFACT", difficulties=levels)
        self.feed.world["Conquests"] = [
            dict(Type="CT_LAB", Variables=["SlowA", "SlowB"], Missions=[stage]),
            dict(Type="CT_HEX", Missions=[dict(missionType="MT_ENDLESS_CAPTURE")])]
        self.snapshot()
        self.read_table("world", "section=Conquests")
        self.read_table("cycles")
        self.assertEqual(self.feed.lookups, [])
        expr = ('archimedea-kind=Deep mission=Disruption AND deviation~Eroding '
                'risk~Bolstered AND Elite-Risk~Ground personal-modifier~SlowA modifier-detail~Aim')
        row, = self.read_table("archimedea", expr)["rows"]
        self.assertEqual(row["risks"], "Bolstered Belligerents")
        self.assertEqual(row["elite_risks"], "Slow Ground | NewRisk")
        self.assertEqual(row["personal_modifiers"], "Slow [SlowA] | Slow [SlowB]")
        self.assertEqual(row["missions"][0], stage)
        for part in ("Disruption (The Murmur)", "Eroding Senses", "Collect glyphs.", "Avoid the sand."):
            self.assertIn(part, row["mission_details"])
        temporal, = self.read_table("archimedea", "archimedea=Temporal")["rows"]
        self.assertEqual(temporal["stages"], "Legacyte Harvest")
        self.assertEqual(self.read_table("archimedea", "mission:Harv")["rows"], [temporal])
        self.assertEqual(self.read_table("archimedea", "archimedea-kind:Temp")["rows"], [])
        self.assertIsNone(temporal["risks"])
        private, = self.read_table("archimedea-personal", expr + " loadout-status=missing_inventory")["rows"]
        self.assertEqual(private["mission_details"], row["mission_details"])
        self.assertEqual(private["modifier_details"], row["modifier_details"])
        self.assertIsNone(private["loadouts"])
        self.assertCountEqual(self.feed.lookups, self.feed.labels)
        self.assertEqual(self.feed.world_reads, 1)
        self.feed.world["Conquests"][0]["Missions"][0]["difficulties"][0]["risks"] = "not an array"
        self.query("refresh_knowledge {source:KNOWLEDGE_WORLD}")
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"archimedea"}'))
        self.assertEqual(len(self.snapshot()), 1)

    def test_name_sources_are_scoped_and_survive_restart_without_affecting_live_status(self):
        self.feed.max_age = 60
        self.feed.labels["/languages.json"] = {"/lotus/notice": dict(value="Tenno update")}
        self.feed.world["Events"] = [
            dict(Messages=[dict(LanguageCode="en", Message="/Lotus/Notice")],
                 Links=[dict(Link="https://example.org")], EventStartDate=1700000000000, Community=True),
            dict(Messages=[dict(LanguageCode="en", Message="/Lotus/Unknown")])]
        page = self.read_table("announcements", "--limit", "1")
        row, = page["rows"]
        self.assertEqual((row["name"], row["link"], row["flags"], row["starts_ms"]),
                         ("Tenno update", "https://example.org", "Community", 1700000000000))
        self.assertEqual(self.feed.lookups, ["/languages.json"])
        self.stop()
        self.feed.down = True
        self.start()
        result = self.read_table("announcements")
        self.assertIn("stale_observed_ms", result)
        self.assertEqual([r["name"] for r in result["rows"]], ["Tenno update", "/Lotus/Unknown"])
        self.assertEqual(self.feed.lookups, ["/languages.json"])
        self.stop()
        saved, = self.root.rglob("labels-*")
        saved.write_bytes(saved.read_bytes().replace(b"Tenno update", b"bad contents"))
        self.feed.down = False
        self.feed.labels["/languages.json"] = {"unusable": 2}
        self.start()
        raw = self.read_table("announcements")
        self.assertNotIn("stale_observed_ms", raw)
        self.assertEqual(raw["rows"][0]["name"], "/Lotus/Notice")
        self.assertNotEqual(page["revision"], raw["revision"])
        self.assertEqual(self.feed.lookups, ["/languages.json"] * 2)
        # Use the new epoch to isolate label revision from daemon identity.
        self.assertIn("CONFLICT", self.query(
            'read_dataset {dataset:"announcements" offset:1 limit:1 as_of_ms:%d expected {epoch:%d revision:%d}}' %
            (page["as_of_ms"], raw["epoch"], page["revision"])))

    def test_searchable_reward_summaries_and_source_codes_coexist(self):
        self.feed.max_age = 60
        self.feed.labels = {
            "/languages.json": {"/reward": dict(value="Fieldron"), "/item": dict(value="Forma"),
                                "/category": dict(value="Equipment")},
            "/sortieData.json": dict(bosses={"BOSS": dict(name="Captain Vor", faction="Grineer")},
                                     modifierTypes={"FOG": "Dense fog"},
                                     modifierDescriptions={"FOG": "Visibility is reduced."}),
            "/syndicatesData.json": {"CetusSyndicate": {"name": "Ostron"}},
            "/upgradeTypes.json": {"GAMEPLAY_KILL_XP_AMOUNT": {"value": "Mission Kill XP"}}}
        reward = dict(credits=2500, itemString="/item", countedItems=[dict(ItemType="/REWARD", ItemCount=3)])
        self.feed.world.update(
            Alerts=[dict(MissionInfo=dict(missionReward=reward, missionType="MT_INTEL", location="SolNode1"))],
            Invasions=[dict(AttackerFaction="FC_CORPUS", DefenderFaction="FC_GRINEER", Count=-12, Goal=4000,
                            AttackerReward=reward, DefenderReward=dict(items=["/item"]), Completed=True)],
            Goals=[dict(Desc="/category", Reward=reward, Count=3, Goal=4)],
            KnownCalendarSeasons=[dict(Season="CST_WINTER", Days=[
                dict(day=2, events=[dict(type="CET_REWARD", reward="/Item")])])],
            SyndicateMissions=[dict(Tag="CetusSyndicate", Nodes=["SolNode1"])],
            GlobalUpgrades=[dict(Upgrade="GAMEPLAY_KILL_XP_AMOUNT")],
            InGameMarket=dict(LandingPage=dict(Categories=[dict(Name="/category")])),
            Descents=[dict(Challenges=[dict(Type="DT_EXCAVATION", Challenge="Unlisted")])],
            Sorties=[dict(Boss="BOSS", Variants=[dict(MissionType="MT_INTEL", Modifier="FOG")])])
        alert, = self.read_table("alerts", "location~Pago reward_text~Fieldron")["rows"]
        self.assertEqual(alert["reward_text"], "Forma | Fieldron x3 | 2500 credits")
        self.assertEqual(alert["reward"], reward)
        invasion, = self.read_table("invasions", "sides~Corpus")["rows"]
        self.assertEqual(invasion["progress"], "defender 12/4000 (complete)")
        self.assertEqual(invasion["attacker_reward_text"], alert["reward_text"])
        self.assertEqual(invasion["defender_reward_text"], "Forma")
        sortie, = self.read_table("sorties", 'boss="Captain Vor"')["rows"]
        self.assertEqual((sortie["faction"], sortie["modifiers"]), ("Grineer", "Dense fog"))
        self.assertIn("Visibility is reduced.", sortie["modifier_details"])
        for table, key, expected in [
                ("goals", "progress", "3/4"), ("calendar", "summary", "Reward: Forma"),
                ("syndicate-missions", "name", "Ostron"), ("global-upgrades", "summary", "Mission Kill XP"),
                ("in-game-market", "summary", "Equipment"), ("descents", "summary", "Excavation: Unlisted")]:
            self.assertEqual(self.read_table(table)["rows"][0][key], expected)
        self.assertCountEqual(self.feed.lookups, [*self.feed.labels, "/factionsData.json"])
        self.assertEqual(self.feed.world_reads, 1)

    def test_resurgence_uses_the_visit_not_schedule_order_and_market_falls_back_to_category(self):
        self.feed.max_age = 60
        self.feed.labels["/languages.json"] = {"/current": dict(value="Current pack")}
        schedule = [dict(Expiry=1667498400000, FeaturedItem="/expired"),
                    dict(Expiry=1801767600000, FeaturedItem="/upcoming"),
                    dict(Expiry=1799349600000, FeaturedItem="/current")]
        self.feed.world.update(
            PrimeVaultTraders=[dict(Expiry=1799349600000, ScheduleInfo=schedule),
                               dict(Expiry=1810000000000, ScheduleInfo=schedule)],
            InGameMarket=dict(LandingPage=dict(Categories=[
                dict(Name="/Lotus/Language/Store/NewPlayerCategoryTitle", CategoryName="NEW_PLAYER"),
                dict(Name="Sale", CategoryName="SALE")])))
        first, second = self.read_table("prime-vault")["rows"]
        self.assertEqual(first["featured"], "Current pack")
        self.assertIsNone(second["featured"])
        self.assertEqual(self.read_table("in-game-market")["rows"][0]["summary"], "New Player | Sale")


    def test_label_refresh_reprojects_current_world_without_fetching_it(self):
        self.feed.max_age = 60
        self.feed.world["Events"] = [dict(Messages=[dict(LanguageCode="en", Message="/Lotus/Notice")])]
        self.feed.labels["/languages.json"] = {"/lotus/notice": dict(value="First")}
        self.assertEqual(self.read_table("announcements")["rows"][0]["name"], "First")
        before = self.read_table("fissures")
        self.feed.labels.update({"/languages.json": {"/lotus/notice": dict(value="Revised")},
                                 "/solNodes.json": {"SolNode1": dict(value="New name", type="Spy")}})
        for key in ["NODES", "LANGUAGES"]:
            self.assertIn("knowledge_receipt", self.query("refresh_knowledge {source:KNOWLEDGE_" + key + "}"))
        self.assertEqual(self.read_table("announcements")["rows"][0]["name"], "Revised")
        after = self.read_table("fissures")
        self.assertNotEqual(before["revision"], after["revision"])
        self.assertEqual(after["rows"][0]["node"], "New name")
        self.assertEqual(self.feed.world_reads, 1)
        self.feed.down = True
        for key in ["NODES", "LANGUAGES"]:
            self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_" + key + "}"))
        self.assertEqual(self.read_table("fissures")["rows"], after["rows"])
        self.assertEqual(self.read_table("announcements")["rows"][0]["name"], "Revised")

    def test_independent_trader_inventory_survives_bad_refresh_and_restart(self):
        url = "/traderInventory.php"
        self.feed.labels[url] = [dict(ItemType="/offer", RegularPrice=1234, PrimePrice=25)]
        request = "refresh_knowledge {source:KNOWLEDGE_TRADER}"
        self.assertIn("knowledge_receipt", self.query(request))
        self.assertEqual(self.feed.lookups, [url])
        args = ("trader-items", "ducats>20", "--fields", "item,credits,ducats")
        stock = self.read_table(*args)
        self.assertEqual(stock["rows"], [dict(item="/offer", credits=1234, ducats=25)])
        self.assertNotIn("stale_observed_ms", stock)
        self.feed.labels[url] = [dict(RegularPrice=99)]
        self.assertIn("PROVIDER", self.query(request))
        self.assertEqual(self.read_table(*args)["rows"], stock["rows"])
        self.assertEqual(self.feed.world_reads, 0)
        self.stop()
        self.feed.down = True
        self.start()
        stale = self.read_table(*args)
        self.assertGreater(stale["stale_observed_ms"], 0)
        self.assertEqual(stale["rows"], stock["rows"])
        self.assertIn("PROVIDER", self.query(request))
        self.assertEqual(self.feed.world_reads, 0)


class WorldSnapshots(WorldHarness):
    def test_snapshot_exports_are_independent_and_validated_before_publish(self):
        cli = [n.client, "--socket", self.path, "--json", "warframe", "refresh"]
        world = self.root / "private" / "state.json"
        trader = world.with_name("offers.json")
        args = ["--world-file", world, "--trader-file", trader]
        url = "/traderInventory.php"
        self.feed.labels[url] = [dict(ItemType="/offer", RegularPrice=1234, PrimePrice=25)]
        self.feed.max_age = 60
        self.assertEqual(self.snapshot()[0]["id"], "initial")
        self.feed.world = dict(ActiveMissions=[mission("archived")])
        result = json.loads(subprocess.check_output([*cli, *args], timeout=5))
        self.assertTrue(result["success"])
        self.assertEqual(json.loads(world.read_text()), self.feed.world)
        self.assertEqual(json.loads(trader.read_text()), self.feed.labels[url])
        self.assertEqual(self.read_table("fissures", "--world-file", world)["rows"][0]["id"], "archived")
        self.assertEqual(self.snapshot()[0]["id"], "initial")
        self.assertEqual(self.read_table("trader-items", "--trader-file", trader, "--fields", "item,ducats")["rows"],
                         [{"item": "/offer", "ducats": 25}])
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (2, 1, [url]))
        saved = world.read_bytes()
        self.feed.world = dict(ActiveMissions=[{"Node": "invalid"}])
        self.feed.labels[url] = [dict(ItemType="/new")]
        result = subprocess.run([*cli, *args], capture_output=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual([r["success"] for r in json.loads(result.stdout)["results"]], [False, True])
        self.assertEqual(world.read_bytes(), saved)
        self.assertEqual(json.loads(trader.read_text()), self.feed.labels[url])
        self.feed.labels[url] = [dict(RegularPrice=99)]
        result = subprocess.run([*cli, "trader", "--trader-file", trader], capture_output=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(json.loads(trader.read_text()), [{"ItemType": "/new"}])

    def test_file_queries_are_isolated_by_content_location_and_labels(self):
        path = self.root / "observed.json"
        other = path.with_name("other.json")
        raw = dict(ActiveMissions=[mission("a"), mission("b")], Conquests=[dict(Type="CT_LAB", RandomSeed=100)],
                   Events=[dict(Messages=[dict(LanguageCode="en", Message="/Lotus/News")])])
        path.write_text(json.dumps(raw))
        other.write_text(json.dumps(dict(ActiveMissions=[mission("other")])))
        args = ("--world-file", path)
        base = [n.client, "--socket", self.path, "--json", "warframe", "query", "fissures", "--world-file"]
        with subprocess.Popen([*base, path], stdout=subprocess.PIPE) as a, \
                subprocess.Popen([*base, other], stdout=subprocess.PIPE) as b:
            self.assertEqual({row["id"] for row in json.loads(a.communicate(timeout=5)[0])["rows"]}, {"a", "b"})
            self.assertEqual(json.loads(b.communicate(timeout=5)[0])["rows"][0]["id"], "other")
        first = self.read_table("fissures", *args, "--limit", "1")
        self.assertEqual(first["rows"][0]["node"], "SolNode1")
        self.assertEqual(self.read_table("world", "section=Conquests", *args, "--fields", "data.Type")["rows"],
                         [{"data.Type": "CT_LAB"}])
        self.assertIn("missing_inventory", str(self.read_table("archimedea-loadouts", *args)))
        self.assertIn("missing_inventory", str(self.read_table("archimedea-personal", *args)))
        self.assertGreater(self.read_table("cycles", *args)["total"], 0)
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (0, 0, []))

        def resume(file):
            return self.query('snapshot_dataset { path:%s query { dataset:"fissures" offset:1 limit:1 '
                              'as_of_ms:%d expected {epoch:%d revision:%d} }}' %
                              (json.dumps(str(file)), first["as_of_ms"], first["epoch"], first["revision"]))
        self.assertIn("dataset_page", resume(path))
        shutil.copy2(path, other)
        self.assertIn("CONFLICT", resume(other))
        before = path.stat()
        path.write_text(path.read_text().replace('"b"', '"c"'))
        os.utime(path, ns=(before.st_atime_ns, before.st_mtime_ns))
        self.assertIn("CONFLICT", resume(path))
        path.write_text(json.dumps(raw))
        os.utime(path, ns=(before.st_atime_ns, before.st_mtime_ns))
        self.assertIn("dataset_page", resume(path))
        self.feed.labels["/languages.json"] = {"/lotus/news": dict(value="Headline")}
        for key in ("NODES", "LANGUAGES"):
            self.assertIn("knowledge_receipt", self.query("refresh_knowledge {source:KNOWLEDGE_" + key + "}"))
        self.assertIn("CONFLICT", resume(path))
        self.assertEqual(self.read_table("fissures", *args)["rows"][0]["node"], "Pago (Kuva Fortress)")
        self.assertEqual(self.read_table("announcements", *args)["rows"][0]["name"], "Headline")
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (0, 1, ["/languages.json"]))
        self.stop()
        self.mirror = "/other"
        self.start()
        self.assertEqual(self.read_table("fissures", *args)["rows"][0]["node"], "SolNode1")
        self.assertNotIn("Headline", str(self.read_table("announcements", *args)))
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (0, 1, ["/languages.json"]))

    def test_file_watch_rereads_atomic_replacements_and_keeps_good_baseline(self):
        path = self.root / "state.json"
        cli = [n.client, "--socket", self.path, "--json", "warframe", "watch", "--world-file", path]
        path.write_text(json.dumps(self.feed.world))
        with subprocess.Popen([*cli, "fissures", "--interval", "1"], stdout=subprocess.PIPE) as watch:
            try:
                first, = json.loads(n.line(watch.stdout))["specs"]
                self.assertEqual(first["added"], ["initial"])
                path.write_text("not a world")
                failed, = json.loads(n.line(watch.stdout))["specs"]
                self.assertIn("error", failed)
                self.assertNotIn("removed", failed)
                next_file = path.with_suffix(".tmp")
                next_file.write_text(json.dumps(dict(ActiveMissions=[mission("replacement")])))
                next_file.replace(path)
                next_page, = json.loads(n.line(watch.stdout))["specs"]
                self.assertTrue(next_page["recovered"])
                self.assertEqual((next_page["added"], next_page["removed"]), (["replacement"], ["initial"]))
            finally:
                watch.terminate()
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (0, 0, []))

    def test_snapshot_ttl_deduplicates_and_failed_downloads_preserve_stale_queries(self):
        path = self.root / "state.json"
        cli = [n.client, "--socket", self.path, "--json", "warframe"]
        opts = ["--world-file", path, "--file-ttl", "60"]
        watch = [*cli, "watch", "--once", *opts, "fissures", "fissures:id=initial"]
        for _ in range(2):
            result = json.loads(subprocess.check_output(watch, timeout=6))
            self.assertEqual([s["added"] for s in result["specs"]], [["initial"], ["initial"]])
        self.assertEqual(self.feed.world_reads, 1)
        stamp = int(time.time()) - 120
        os.utime(path, (stamp, stamp))
        self.feed.down = True
        query = subprocess.run([*cli, "query", "fissures", *opts], capture_output=True, timeout=6, check=True)
        page = json.loads(query.stdout)
        self.assertEqual(page["stale_observed_ms"], stamp * 1000)
        self.assertEqual(page["rows"][0]["id"], "initial")
        self.assertEqual(self.feed.world_reads, 2)
        result = subprocess.run(watch, capture_output=True, timeout=6)
        self.assertNotEqual(result.returncode, 0)
        for entry in json.loads(result.stdout)["specs"]:
            self.assertIn("stale", entry["error"])
            self.assertNotIn("added", entry)
        self.assertEqual(self.feed.world_reads, 3)
        self.assertEqual(json.loads(path.read_text()), self.feed.world)
        self.assertEqual(path.stat().st_mtime, stamp)

    def test_snapshot_protocol_and_command_reject_mismatched_authority(self):
        path = self.root / "state.json"
        link = self.root / "link"
        link.symlink_to(path)
        cli = [n.client, "--socket", self.path, "--json"]
        for args in (["warframe", "query", "mods", "--world-file", path, "--file-ttl", "60"],
                     ["warframe", "query", "teshin", "--world-file", path],
                     ["warframe", "query", "world", "--file-ttl", "60"],
                     ["warframe", "query", "world", "--file-ttl", "10", "--world-file", path],
                     ["warframe", "watch", "world", "--once", "--trader-file", path],
                     ["warframe", "refresh", "--world-file", link],
                     ["warframe", "refresh", "--world-file", path, "--trader-file", path],
                     ["mcp", "--world-file", path]):
            result = subprocess.run([*cli, *args], input=b"", capture_output=True, timeout=4)
            self.assertNotEqual(result.returncode, 0, args)
        self.assertFalse(path.exists())
        self.assertTrue(link.is_symlink())
        self.assertIn("INVALID", self.query("export_snapshot {source:KNOWLEDGE_NODES}"))
        for source, dataset in [("relative", "world"), (str(path), "player"), (str(path), "teshin")]:
            self.assertIn("INVALID", self.query('snapshot_dataset { path:%s query { dataset:"%s" }}' %
                                                (json.dumps(source), dataset)))
        path.write_text("[]")
        self.assertIn("PROVIDER", self.query('snapshot_dataset { path:%s query { dataset:"world" }}' %
                                             json.dumps(str(path))))
        self.assertEqual((self.feed.world_reads, self.feed.node_reads, self.feed.lookups), (0, 0, []))


    def test_nested_array_filters_project_typed_members_and_sort_by_first_value(self):
        path = self.root / "arrays.json"
        rows = [{"Items": [{"Price": 3, "Type": "a"}, {"Price": 10, "Type": "b", "Number": "12"}]},
                {"Items": [{"Price": 8, "Type": "c"}, {"Price": 6, "Type": "d"}]},
                {"Items": [{"Price": None}, {}]},
                {"Items": [[{"Price": -1}, {"Price": 12.5}]]}]
        path.write_text(json.dumps(dict(ActiveMissions=[], NewSection=rows)))

        def select(expression, *options):
            return self.read_table("world", "section=NewSection " + expression,
                                   "--world-file", path, "--fields", "index,data.Items.Price", *options)["rows"]

        self.assertEqual(select("data.Items.Price>7", "--order", "-data.Items.Price"),
                         [{"index": 1, "data.Items.Price": [8, 6]},
                          {"index": 0, "data.Items.Price": [3, 10]},
                          {"index": 3, "data.Items.Price": [-1, 12.5]}])
        # Row 3 has an array at index 0: selecting that element still expands the inner list.
        self.assertEqual([r["index"] for r in select("data.Items.0.Price>7")], [1, 3])
        self.assertEqual(select("data.Items.0.0.Price>7"), [])
        self.assertEqual([r["index"] for r in select("data.Items.0.1.Price>7")], [3])
        self.assertEqual([r["index"] for r in select("data.Items.Number>7")], [0])
        self.assertEqual([r["index"] for r in select("data.Items.Price!=10|8")], [2, 3])
        self.assertEqual([r["index"] for r in select('data.Items.Type~B')], [0])
        self.assertEqual(select("data.Items.Price=null"), [{"index": 2, "data.Items.Price": None}])
        self.assertEqual([r["index"] for r in select("", "--order", "data.Items.Price")], [3, 0, 1, 2])
        first = self.read_table("world", "section=NewSection index=0", "--world-file", path,
                                "--fields", "data.Items.*.Price,data.Items.0.*,data.Items.0.Type")["rows"][0]
        self.assertEqual(first, {"data.Items.*.Price": [3, 10], "data.Items.0.*": [3, "a"], "data.Items.0.Type": "a"})
        self.assertEqual(self.feed.world_reads, 0)


    def test_nested_text_order_and_substring_defaults(self):
        path = self.root / "titles.json"
        titles = ["Zebra", "apple", "APPLE", "\u00e9t\u00e9", "\u00c9t\u00e9"]
        rows = [dict(Items=[dict(Title=title), dict(Title="Second")]) for title in titles]
        path.write_text(json.dumps(dict(ActiveMissions=[], NewSection=rows)))

        def indices(expr, order):
            page = self.read_table("world", "section=NewSection " + expr, "--world-file", path,
                                   "--order", order, "--fields", "index")
            return [r["index"] for r in page["rows"]]

        self.assertEqual(indices("", "data.Items.Title"), [1, 2, 0, 3, 4])
        self.assertEqual(indices("", "-data.Items.Title"), [3, 4, 0, 1, 2])
        self.assertEqual(indices("", "section,data.Items.Title,-index"), [2, 1, 0, 4, 3])
        self.assertEqual(indices("data.Items.Title:\u00e9T", "index"), [3, 4])
        self.assertEqual(indices("data.Items.Title=\u00e9T", "index"), [])
        self.assertEqual(indices("data.Items.Title!=\u00c9T\u00c9", "index"), [0, 1, 2])

    def test_export_larger_than_a_normal_reply_and_reject_oversized_replacement(self):
        file = self.root / "large.json"
        call = [n.client, "--socket", self.path, "--json", "warframe", "refresh", "--world-file", file]
        self.feed.world["Unrelated"] = "x" * (4 << 20)
        self.assertEqual(json.loads(subprocess.check_output(call, timeout=15)), {"refreshed": "world"})
        self.assertEqual(json.loads(file.read_bytes()), self.feed.world)
        before = file.stat()
        self.feed.world["Unrelated"] *= 2
        result = subprocess.run(call, capture_output=True, timeout=15)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((file.stat().st_size, file.stat().st_ino), (before.st_size, before.st_ino))
        self.assertEqual(self.read_table("fissures", "--world-file", file)["rows"][0]["id"], "initial")


    def test_announcement_language_selects_before_matching_watching_and_paging(self):
        self.feed.max_age = 60
        self.feed.world["Events"] = [
            dict(_id="news", Messages=[{}, dict(LanguageCode="fr", Message="Bonjour"),
                                       dict(LanguageCode="en", Message="Hello"),
                                       dict(LanguageCode="de", Message="Hallo")]),
            dict(_id="other", Messages=[dict(LanguageCode="es", Message="Hola")])]
        first = self.read_table("announcements", "--limit", "1")
        self.assertEqual(first["rows"][0]["name"], "Hello")
        self.assertEqual(self.read_table("announcements", "--lang", "en")["revision"], first["revision"])
        self.assertEqual(self.read_table("announcements", "--lang", "it")["rows"][0]["name"], "Bonjour")
        translated = self.read_table("announcements", "Hallo", "--lang", "de")
        self.assertEqual([r["name"] for r in translated["rows"]], ["Hallo"])
        self.assertNotEqual(first["revision"], translated["revision"])
        self.assertEqual(self.read_table("announcements", "Hello", "--lang", "de")["rows"], [])
        raw = self.read_table("announcements", "data.Messages.Message=Hello", "--lang", "de")
        self.assertEqual([r["name"] for r in raw["rows"]], ["Hallo"])
        self.assertIn("CONFLICT", self.query(
            'read_dataset {dataset:"announcements" language:"de" offset:1 limit:1 as_of_ms:%d '
            'expected {epoch:%d revision:%d}}' % (first["as_of_ms"], first["epoch"], first["revision"])))
        self.assertIn("INVALID", self.query('read_dataset {dataset:"world" language:"de"}'))
        self.assertIn("INVALID", self.query('read_dataset {dataset:"announcements" language:"de!"}'))
        path = self.root / "localized.json"
        path.write_text(json.dumps(self.feed.world))
        args = ["--lang", "de", "--world-file", path]
        group = self.read_table("announcements,fissures", *args)["results"]
        self.assertEqual([r["name"] for r in group[0]["rows"]], ["Hallo", "Hola"])
        self.assertEqual(group[1]["rows"][0]["id"], "initial")
        watch = [n.client, "--socket", self.path, "--json", "warframe", "watch", "--once", *args,
                 "announcements:Hallo", "announcements:Hello", "fissures"]
        result = json.loads(subprocess.check_output(watch, timeout=6))
        self.assertEqual([s["added"] for s in result["specs"]], [["news"], [], ["initial"]])


if __name__ == "__main__":
    unittest.main(argv=[__file__, *cases])
