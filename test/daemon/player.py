"""Player source fidelity, privacy, projection and query coverage across service restarts."""
import ast
import json
import lzma
import os
import re
import subprocess
import time
import unittest
import zlib
from unittest.mock import patch

import notifications as n
from feed import LocalFeed
from foundry import attach
from reference import INDEX, MANIFEST, PARTS


def payload(doc):
    raw = json.dumps(doc, separators=(",", ":")).encode()
    return "".join(f"\\{v:03o}" for v in len(raw).to_bytes(4, "little") + zlib.compress(raw))


def archived_sources(path):
    # Do not go through the daemon's query path: it sanitizes again on read.
    saved = n.protocol("decode", "SavedInventory", path.read_bytes(), "warframe/inventory.proto")
    documents = {}
    for line in saved.decode().splitlines():
        name, _, literal = line.strip().partition(": ")
        if name not in {"inventory_source", "native_source", "sources"}:
            continue
        raw = ast.literal_eval("b" + literal)
        if name != "sources":
            size = int.from_bytes(raw[:4], "little")
            raw = zlib.decompress(raw[4:])
            assert len(raw) == size
        documents[name] = json.loads(raw)
    return documents


class PlayerClient(n.Harness):
    def setUp(self):
        super().setUp()
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))

    def cli(self, *args):
        call = subprocess.run([n.client, "--socket", self.path, "--json", "warframe", *args],
                              capture_output=True, text=True, timeout=8)
        self.assertEqual(call.returncode, 0, call.stderr)
        return json.loads(call.stdout)


class Player(PlayerClient, unittest.TestCase):
    def test_player_watch_credits_and_projection_boundaries(self):
        for invalid in ("view:99", "applied { epoch:1 }", "applied { revision:1 }"):
            self.assertIn("INVALID", self.query("watch_player { " + invalid + " }"))
        self.assertIn("CONFLICT", self.query("watch_player { view:FULL }", self.game))
        aux = json.dumps(json.dumps({"game": {"pid": 23, "running": True}, "account": {"private": "hidden"}}))
        report = 'report_health { build:"test" player_sources:' + aux + ' }'
        self.query(report, self.game)
        initial = self.query("watch_player {}")
        self.assertIn('fields: "source"', initial)
        self.assertNotIn("json:", initial)
        self.assertNotIn("hidden", initial)
        hud = self.query("watch_player { view:HUD }")
        self.assertIn('fields: "hud"', hud)
        self.assertNotIn("hidden", hud)
        epoch = int(initial.split("epoch: ")[1].splitlines()[0])
        revision = int(initial.split("revision: ")[1].splitlines()[0])
        credit = f"watch_player {{ applied {{ epoch:{epoch} revision:{revision} }} }}"
        reader = self.connect()
        reader.sendall(n.encode(credit))
        self.query(report, self.game)
        self.assertIn("stock_receipt", self.query('''observe_stock {
            sequence:1 more:true counts {item:"Private" owned:2}
        }''', self.game))
        self.assertEqual(self.query("watch_player {}"), initial)
        self.assertIn("published: true", self.query("observe_stock { sequence:1 part:1 }", self.game))
        update = n.receive(reader)
        self.assertIn(f"revision: {revision + 1}", update)
        self.assertIn('text: "inventory"', update)
        self.assertNotIn("json:", update)
        self.assertNotIn("Private", update)
        # A change between credits must not require another publication to wake the reader.
        self.assertEqual(self.query(credit), update)
        self.game.close()
        cleared = self.query(f"watch_player {{ view:HUD applied {{ epoch:{epoch} revision:{revision + 1} }} }}")
        self.assertIn('text: "clear"', cleared)
        self.assertNotIn("pid", cleared)

    def test_malformed_inventory_is_not_an_empty_full_projection(self):
        self.assertIn("published: true", self.query(
            'observe_stock { sequence:1 baseline:1 inventory_source:"bad" }', self.game))
        self.assertIn('text: "inventory"', self.query("watch_player {}"))
        self.assertIn("INVALID", self.query("watch_player { view:FULL }"))

    def test_typed_and_raw(self):
        raw = {
            "LastInventorySync": {"$oid": "sync"},
            "PlayerLevel": 7,
            "MiscItems": [{"ItemType": "/part", "ItemCount": 2}],
            "Missions": [{"Tag": "Earth", "Completes": 7}, {"Tag": "Mars", "Completes": 12}],
            "Suits": [{"ItemType": "/suit", "ItemId": {"$oid": "s"}, "Features": 3, "Configs": [
                {"Name": "Daily", "Upgrades": [None, {"$oid": "m"}]}]}],
            "Upgrades": [{"ItemType": "/mod", "ItemId": {"$oid": "m"}, "UpgradeFingerprint": '{"lvl":5}'}],
            "LoadOutPresets": {"NORMAL": [{"ItemId": "l", "s": {"ItemId": "s", "mod": 0}}]},
            "CurrentLoadOutIds": ["l"],
            "Affiliations": [{"Tag": "Red", "Standing": -64}],
            "ChallengeProgress": [{"Name": "challenge", "Progress": 12}],
            "NewStuff": [{"Future": [{"Count": 6, "token": "must-not-store"}]}],
            "Unknown": 0,
            "NewSection": {"Nested": ["unlisted"]},
            "access_token": "must-not-store",
        }
        aux = json.dumps(json.dumps({"account": {"archimedea_seed": 42, "apiKey": "must-not-store"},
                                     "collector": {"debug_output_active": True}}))
        self.query('report_health { build:"test" player_sources:' + aux + ' }', self.game)
        http = payload({"raw": raw, "sync": {"$oid": "sync"}, "profile": {"focus_capacity": 123}})
        fields = {"MiscItems": [{"ItemType": "/part", "ItemCount": 3}]}
        native = payload({"fields": fields, "sync": "sync", "authorization": "must-not-store"})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 profile {{name:"Pilot" level:7 platinum:0}} equipment {{item:"/suit"}}
            inventory_source:"{http}" native_source:"{native}"
        }}''', self.game))
        one = self.cli("player")
        self.assertTrue(one["live"])
        self.assertNotIn("must-not-store", json.dumps(one))
        self.assertEqual(one["data"]["account"]["archimedea_seed"], 42)
        self.assertEqual(one["data"]["inventory_http"]["raw"]["MiscItems"][0]["ItemCount"], 2)
        self.assertEqual(one["data"]["inventory_native"]["fields"], fields)
        self.assertEqual(one["data"]["inventory"]["raw"]["MiscItems"], fields["MiscItems"])
        self.assertEqual(one["data"]["inventory"]["raw"]["Unknown"], 0)

        def rows(expr, columns, *args):
            return self.cli("query", "player", expr, "--fields", columns, *args)["rows"]

        self.assertEqual(rows("type:player_mission AND data.Completes>=7", "tag,completes",
                              "--view", "typed", "--order=-data.Completes"),
                         [{"tag": "Mars", "completes": 12}, {"tag": "Earth", "completes": 7}])
        self.assertEqual(rows("type:player_config typed.upgrade_slots.0.rank=5", "equipment_id,typed.upgrade_slots.0.item_type"),
                         [{"equipment_id": "s", "typed.upgrade_slots.0.item_type": "/mod"}])
        self.assertEqual(rows("type:player_loadout_slot", "loadout_id,slot,item_type"),
                         [{"loadout_id": "l", "slot": "s", "item_type": "/suit"}])
        self.assertEqual(rows("type:player_upgrade equipped:true", "typed.equipped_in.0.slot,rank"),
                         [{"typed.equipped_in.0.slot": 1, "rank": 5}])
        self.assertEqual(rows("type:player_equipment AND typed.features.double_capacity:true",
                              "typed.features.utility_slot"), [{"typed.features.utility_slot": True}])
        self.assertEqual(rows("type:player_profile", "platinum,credits"), [{"platinum": 0, "credits": None}])
        self.assertEqual(rows("type:player_affiliation standing<0", "tag,standing"), [{"tag": "Red", "standing": -64}])
        self.assertEqual(rows("type=player_mission tier=0", "tag,tier", "--order", "tag"),
                         [dict(tag="Earth", tier=0), dict(tag="Mars", tier=0)])
        self.assertEqual(rows("type=player_affiliation title=0", "tag,standing"), [dict(tag="Red", standing=-64)])
        self.assertEqual(rows("type:player_challenge", "progress"), [{"progress": 12}])
        self.assertEqual(rows("collection:NewStuff", "data.Future"), [{"data.Future": [{"Count": 6}]}])
        self.assertEqual(rows("unlisted OR NotInData", "type"), [{"type": "player_raw"}])
        self.assertEqual(rows("origin=inventory.raw.PlayerLevel", "type,data.PlayerLevel"),
                         [{"type": "player_profile", "data.PlayerLevel": 7}])
        self.assertEqual(rows("view=raw origin=inventory.raw.PlayerLevel", "type"), [{"type": "player_raw"}])
        self.assertEqual(rows("view=typed AND type=player_loadout active=true", "id"), [{"id": "l"}])
        self.assertEqual(rows("source=inventory_http data.raw.MiscItems.0.ItemCount=2", "type"),
                         [{"type": "player_source"}])
        self.assertEqual(rows("data.inventory.raw.NewSection.Nested.0=unlisted", "type"), [{"type": "player"}])
        self.assertEqual(len(rows("view=both origin=inventory.raw.Suits.0.Configs.0", "type")), 2)
        self.assertIn("INVALID", self.query('read_dataset {dataset:"player" filter:"view=merged"}'))
        self.assertEqual(len(rows("collection:Missions", "type", "--view", "both")), 4)
        self.assertEqual(rows("type:player_mission", "tag", "--offset", "1", "--order=-data.Completes"),
                         [{"tag": "Earth"}])
        self.assertEqual(rows("type:player_mission", "tag", "--offset", "99"), [])
        self.assertEqual(rows("collection:Missions data.Tag:Mars", "type,data", "--view", "raw"),
                         [{"type": "player_raw", "data": raw["Missions"][1]}])
        self.game.close()
        self.assertIn("dataset_page", self.query('read_dataset {dataset:"player" fields:"live"}'))
        self.stop()
        stored = archived_sources(self.root / "warframe/inventory.pb")
        self.assertNotIn("must-not-store", json.dumps(stored))
        self.assertEqual(stored["sources"]["account"], {"archimedea_seed": 42})
        self.assertEqual(stored["native_source"]["fields"], fields)
        self.assertEqual(stored["inventory_source"]["raw"]["NewStuff"], [{"Future": [{"Count": 6}]}])
        self.start()
        saved = self.cli("player")
        self.assertFalse(saved["live"])
        one["data"]["game"]["running"] = False
        self.assertEqual(one["data"], saved["data"])
        self.assertEqual(self.cli("player", "type:player_profile", "--fields", "player_level,focus_capacity")["rows"],
                         [{"player_level": 7, "focus_capacity": 123}])

    def test_discover_sanitized_keys_and_scalars(self):
        raw = {"NewStuff": [{"Future": [{"Count": 2**53 + 1, "Ratio": -12.75, "Seen": False,
                                         "token": "private-marker"}]}, {"Other": "unrelated"}],
               "Suits": [{"ItemType": "/suit", "Features": 1}]}
        source = payload({"raw": raw})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{source}"
        }}''', self.game))
        for live in (True, False):
            if not live:
                self.game.close()
                self.stop()
                self.start()
            for term in ("fUTure", str(2**53 + 1), "-12.75", "false", "token", "private-marker"):
                with self.subTest(live=live, term=term):
                    rows = self.cli("query", "player", f"collection=NewStuff {term}", "--fields", "path,live")["rows"]
                    expected = [] if term in ("token", "private-marker") else [dict(path="raw.NewStuff.0", live=live)]
                    self.assertEqual(rows, expected)
            rows = self.cli("player", "double_capacity", "--view", "typed", "--fields", "type")["rows"]
            self.assertEqual(rows, [dict(type="player_equipment")])

    def test_player_default_pages_and_dynamic_scalar_filters(self):
        raw = {"Missions": [{"Tag": "Zebra", "Completes": 3}, {"Tag": "Mars", "Completes": 12},
                            {"Tag": "apple", "Completes": 7}],
               "Affiliations": [{"Tag": "Zulu", "Initiated": True}]}
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{payload({"raw": raw})}"
        }}''', self.game))

        def tags(expr, *options):
            page = self.cli("query", "player", expr, "--fields", "tag", *options)
            return [row["tag"] for row in page["rows"]]

        combined = "type=player_mission|player_affiliation"
        self.assertEqual(tags(combined), ["Zulu", "apple", "Mars", "Zebra"])
        self.assertEqual(tags(combined, "--offset", "1", "--limit", "1"), ["apple"])
        self.assertEqual(tags(combined, "--order", "name", "--limit", "1"), ["apple"])
        self.assertEqual(tags("collection:Miss"), [])
        for expr in ("data.Tag:ar", "typed.tag:ar", "name:ar", "data.Completes~2", "data.Completes:2",
                     "data.Completes=12", "data.Completes>=012", "completes=012"):
            self.assertEqual(tags("collection:Missions " + expr), ["Mars"], expr)
        for expr in ("data.Completes=012", "data.Tag=ar", "data.tag:ar"):
            self.assertEqual(tags("collection:Missions " + expr), [], expr)
        self.assertEqual(tags("collection:Missions data.Completes!=012"), ["apple", "Mars", "Zebra"])
        self.assertEqual(tags("type=player_affiliation data.Initiated~ru"), ["Zulu"])
        self.assertEqual(tags("type=player_affiliation data.Initiated=1"), [])
        self.assertEqual(tags("type=player_affiliation data.Initiated!=TRUE"), [])
        self.assertIn("INVALID", self.query('read_dataset {dataset:"player" filter:"live>false"}'))

    def test_family_defaults_are_typed_only(self):
        raw = {
            "Missions": [{"Tag": "Normal"}, {"Tag": "Steel", "Tier": 1, "Completes": 3}],
            "Affiliations": [{"Tag": "Red"}],
            "FocusUpgrades": [{"ItemType": "/focus"}, {"ItemType": "/max", "Level": 4, "IsUniversal": True}],
            "XPInfo": [{"ItemType": "/gear"}],
            "ChallengeProgress": [{"Name": "Challenge"}],
        }
        source = payload({"raw": raw})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{source}"
        }}''', self.game))
        for live in (True, False):
            if not live:
                self.stop()
                self.start()
            for kind, fields in [
                    ("mission", dict(tier=0, completes=0)),
                    ("affiliation", dict(title=0, standing=0)),
                    ("focus_upgrade", dict(level=0, is_universal=False)),
                    ("mastery", dict(xp=0)),
                    ("challenge", dict(progress=0))]:
                with self.subTest(kind=kind, live=live):
                    filters = " ".join(f"{k}={json.dumps(v)}" for k, v in fields.items())
                    rows = self.cli("player", f"type=player_{kind} {filters}", "--fields", "typed,data,live")["rows"]
                    self.assertEqual(len(rows), 1)
                    self.assertEqual(rows[0]["live"], live)
                    self.assertEqual({k: rows[0]["typed"][k] for k in fields}, fields)
                    self.assertEqual(rows[0]["data"], raw[rows[0]["typed"]["collection"]][0])
            self.assertEqual(self.cli("player", "type=player_focus_upgrade is_universal=true", "--fields",
                                      "level,is_universal")["rows"], [dict(level=4, is_universal=True)])
            self.assertEqual(self.cli("player", "type=player_mission tier=1", "--fields", "completes,xp")["rows"],
                             [dict(completes=3, xp=None)])
            self.assertEqual(self.cli("player")["data"]["inventory"]["raw"], raw)

    def test_player_record_families_and_envelope_survive_restart(self):
        raw = {
            "PlayerLevel": 7,
            "XPInfo": [{"ItemType": "/suit", "XP": 22}],
            "PendingRecipes": [{"ItemType": "/recipe", "CompletionDate": {"time": 18}}],
            "Missions": [{"Tag": "Earth", "Completes": 5}],
            "Affiliations": [{"Tag": "Red", "Standing": -64}],
            "FocusUpgrades": [{"ItemType": "/focus", "IsUniversal": False}],
            "FocusXP": {"School": 41},
            "PlayerSkills": {"Pilot": 4},
            "Boosters": [{"ItemType": "/boost", "ExpiryDate": 72}],
            "ChallengeProgress": [{"Name": "Challenge", "Progress": 42}],
            "MiscItems": [{"ItemType": "/part", "ItemCount": 6}],
            "Pets": [{"ItemType": "/pet", "ItemId": "owned"}],
            "Suits": [{"ItemType": "/suit", "ItemId": "s", "Configs": [{"Name": "Daily"}]}],
            "LoadOutPresets": {"NORMAL": [{"ItemId": "l", "s": {"ItemId": "s"}}]},
            "RawUpgrades": [{"ItemType": "/mod", "ItemCount": 2}],
            "Extra": [{"Value": v} for v in (2**53+1, 4, -3, 1.5, 2**53, 0)],
        }
        envelope = {"raw": raw, "collected_at": 12, "profile": {"extension": {"value": 24}}}
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 profile {{name:"Pilot" level:7}}
            inventory_source:"{payload(envelope)}"
        }}''', self.game))
        expected = {"player_" + name for name in (
            "affiliation", "booster", "challenge", "config", "equipment", "focus_pool", "focus_upgrade",
            "item", "loadout", "loadout_slot", "mastery", "mission", "profile", "recipe", "skill", "stack", "upgrade")}
        for live in (True, False):
            if not live:
                self.stop()
                self.start()
            with self.subTest(live=live):
                view = self.cli("player", "--view", "typed", "--fields", "type,live")
                self.assertEqual({row["type"] for row in view["rows"]}, expected)
                self.assertEqual({row["live"] for row in view["rows"]}, {live})
                meta = self.cli("query", "player", "origin=inventory.collected_at", "--fields", "data")
                self.assertEqual(meta["rows"], [{"data": 12}])
                self.assertEqual(self.cli("player")["data"]["inventory"]["profile"]["extension"], {"value": 24})
                values = self.cli("player", "collection=Extra data.Value>-4", "--fields", "data.Value",
                                  "--order", "data.Value")
                self.assertEqual([r["data.Value"] for r in values["rows"]], [-3, 0, 1.5, 4, 2**53, 2**53+1])
                small = self.cli("player", "collection=Extra data.Value<2.5", "--fields", "data.Value",
                                 "--order=-data.Value")
                self.assertEqual([r["data.Value"] for r in small["rows"]], [1.5, 0, -3])

    def test_native_update_retains_baseline_and_accepts_late_profile(self):
        http = payload({"sync": "sync", "raw": {"Extra": {"flag": True}}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 profile {{level:7}} inventory_source:"{http}"
        }}''', self.game))
        for seq, change, expected in [(2, "", 7), (3, 'profile {name:"Pilot" level:8}', 8)]:
            native = payload({"sync": "sync", "fields": {"ExtraCount": seq}})
            self.assertIn("published: true", self.query(f'''observe_stock {{
                sequence:{seq} baseline:1 {change} native_source:"{native}"
            }}''', self.game))
            inventory = self.cli("player")["data"]["inventory"]
            self.assertEqual(inventory["raw"], {"Extra": {"flag": True}, "ExtraCount": seq})
            self.assertEqual(inventory["profile"]["player_level"], expected)

    def test_inventory_update_preserves_only_matching_extra_fields(self):
        part = dict(ItemType="/part", ItemCount=2, LastAdded=71, ItemName="Original", Extra={"future": 4})
        recipe = dict(ItemType="/recipe", ItemCount=1, LastAdded=17, ItemName="Old")
        job = dict(ItemId={"$oid": "job"}, ItemType="/recipe", CompletionDate=3, TargetItemId="old",
                   TargetFingerprint="old", IngredientId="old", Extra=42)
        raw = dict(MiscItems=[part, dict(ItemType="/removed", ItemCount=4)], Recipes=[recipe],
                   PendingRecipes=[job], Other=[dict(ItemType="/part", Extra="old")])
        fields = dict(MiscItems=[dict(ItemType="/new", ItemCount=1), dict(ItemType="/part", ItemCount=7)],
                      Recipes=[dict(ItemType="/recipe", ItemCount=0, ItemName="New")],
                      PendingRecipes=[dict(ItemId="job", ItemType="/recipe", CompletionDate=8),
                                      dict(ItemId="other", ItemType="/recipe")],
                      Other=[dict(ItemType="/part")])
        http = payload({"raw": raw, "sync": {"$oid": "sync"}})
        native = payload({"fields": fields, "sync": "sync"})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:2 baseline:1 native_source:"{native}"
        }}''', self.game))
        expected = dict(MiscItems=[dict(part, ItemCount=7), fields["MiscItems"][0]],
                        Recipes=[dict(recipe, ItemCount=0, ItemName="New")],
                        PendingRecipes=[dict(fields["PendingRecipes"][0], Extra=42), fields["PendingRecipes"][1]],
                        Other=fields["Other"])
        for live in (True, False):
            if not live:
                self.game.close()
                self.stop()
                self.start()
            snapshot = self.cli("player")
            self.assertEqual(snapshot["live"], live)
            self.assertEqual(snapshot["data"]["inventory_http"]["raw"], raw)
            self.assertEqual(snapshot["data"]["inventory_native"]["fields"], fields)
            self.assertEqual(snapshot["data"]["inventory"]["raw"], expected)
            rows = self.cli("player", "type=player_stack item_type=/part", "--fields",
                            "count,item_name,typed.last_added,data.Extra.future")["rows"]
            self.assertEqual(rows, [{"count": 7, "item_name": "Original", "typed.last_added": 71,
                                     "data.Extra.future": 4}])

    def test_inventory_update_never_guesses_ambiguous_or_missing_identities(self):
        row = dict(ItemType="/part", ItemCount=1, Extra="private-to-this-row")
        raw = dict(MiscItems=[row, row], Recipes=[row], PendingRecipes=[dict(ItemType="/recipe", Extra=10)])
        current = dict(ItemType="/part", ItemCount=2)
        fields = dict(MiscItems=[current], Recipes=[current, current], PendingRecipes=[dict(ItemType="/recipe")])
        http = payload(dict(raw=raw, sync="sync"))
        native = payload(dict(fields=fields, sync="sync"))
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}" native_source:"{native}"
        }}''', self.game))
        self.assertEqual(self.cli("player")["data"]["inventory"]["raw"], fields)

    def test_inventory_merge_requires_positive_sync_identity(self):
        for sequence, (before, after) in enumerate([({}, {}), ({"sync": "a"}, {"sync": "b"})], 1):
            with self.subTest(before=before, after=after):
                http = payload(dict(before, raw={"MiscItems": [dict(ItemType="/part", LastAdded=71)]}))
                native = payload(dict(after, fields={"MiscItems": [dict(ItemType="/part", ItemCount=2)]}))
                self.assertIn("published: true", self.query(f'''observe_stock {{
                    sequence:{sequence} baseline:{sequence} inventory_source:"{http}" native_source:"{native}"
                }}''', self.game))
                self.assertIn("INVALID", self.query('read_dataset {dataset:"player" fields:"data"}'))

    def test_full_document_above_normal_frame_size_without_gear(self):
        # Simulate an unknown inventory collection which has no gear projection.
        text = "saved" * 450000
        http = payload({"sync": "sync", "raw": {"Future": text}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 profile {{name:"Pilot"}} inventory_source:"{http}"
        }}''', self.game))
        self.assertIn("BUSY", self.query('read_dataset {dataset:"equipment"}'))
        result = self.cli("player")
        self.assertEqual(result["data"]["inventory_http"]["raw"]["Future"], text)
        self.assertEqual(result["data"]["inventory"]["raw"]["Future"], text)


    def test_full_document_without_compact_profile_outlives_counts_and_restart(self):
        envelope = {"raw": {"PlayerLevel": 7, "Unknown": [{"Value": 42}]},
                    "profile": {"player_name": "Pilot", "extension": True}, "access_token": "never-save"}
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{payload(envelope)}"
        }}''', self.game))
        self.assertIn("published: true", self.query('observe_stock {sequence:2 counts {item:"/part" owned:2}}',
                                                     self.game))
        self.game.close()
        saved = self.cli("player")
        self.assertFalse(saved["live"])
        self.assertEqual(saved["data"]["inventory"]["raw"], envelope["raw"])
        self.stop()
        stored = archived_sources(self.root / "warframe/inventory.pb")
        self.assertNotIn("never-save", json.dumps(stored))
        self.start()
        self.assertEqual(self.cli("player", "type:player_profile", "--fields",
                                  "player_level,player_name,typed.extension")["rows"],
                         [{"player_level": 7, "player_name": "Pilot", "typed.extension": True}])


    def report_account(self, seed):
        sources = json.dumps(json.dumps({"account": {"archimedea_seed": seed, "apiKey": "never-save"}}))
        report = 'report_health { build:"test" player_sources:' + sources + ' }'
        self.assertIn("receipt", self.query(report, self.game))

    def test_late_sources_are_paired_before_count_only_publication(self):
        self.report_account(10)
        raw = {"PlayerLevel": 7, "Future": [42]}
        http = payload({"raw": raw})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.report_account(11)
        self.report_account(12)
        live = self.cli("player")
        self.assertEqual(live["data"]["account"], {"archimedea_seed": 12})
        self.assertIn("published: true", self.query('observe_stock {sequence:2 counts {item:"/part" owned:2}}',
                                                     self.game))
        # No complete inventory is current for this later account report.
        self.report_account(13)
        self.game.close()
        saved = self.cli("player")
        self.assertFalse(saved["live"])
        self.assertEqual(saved["updated_ms"], live["updated_ms"])
        self.assertEqual(saved["data"]["account"], live["data"]["account"])
        self.assertEqual(saved["data"]["inventory"]["raw"], raw)
        self.stop()
        stored = archived_sources(self.root / "warframe/inventory.pb")
        self.assertEqual(stored["sources"], {"account": {"archimedea_seed": 12}})
        self.start()
        self.assertEqual(self.cli("player")["data"], saved["data"])

    def test_shutdown_saves_late_sources_without_reusing_them_for_another_lease(self):
        http = payload({"raw": {"PlayerLevel": 7}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.report_account(23)
        self.stop()
        stored = archived_sources(self.root / "warframe/inventory.pb")
        self.assertEqual(stored["sources"], {"account": {"archimedea_seed": 23}})
        self.start()
        self.assertEqual(self.cli("player")["data"]["account"], {"archimedea_seed": 23})
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))
        http = payload({"raw": {"PlayerLevel": 8}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.game.close()
        saved = self.cli("player")["data"]
        self.assertEqual(saved["inventory"]["raw"], {"PlayerLevel": 8})
        self.assertNotIn("account", saved)

    def test_offline_restore_distinguishes_missing_damaged_and_repaired_inventory(self):
        self.game.close()
        self.stop()
        self.start()
        full = "watch_player {view:FULL}"
        dataset = 'read_dataset {dataset:"player" fields:"data"}'
        self.assertIn('text: "initial"', self.query(full))
        self.assertIn("BUSY", self.query(dataset))
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))
        http = payload({"raw": {"PlayerLevel": 7}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.game.close()
        self.assertEqual(self.cli("player")["data"]["inventory"]["raw"]["PlayerLevel"], 7)
        self.stop()
        path = self.root / "warframe/inventory.pb"
        saved = path.read_bytes()

        def snapshot(document=http, observed=1, extra=""):
            return n.protocol("encode", "SavedInventory", f'''version:1 observed_at_ms:{observed}
                stock {{ sequence:1 baseline:1 inventory_source:"{document}" }} {extra}'''.encode(),
                              "warframe/inventory.proto")

        for cause, broken in (("empty", b""), ("future", snapshot(observed=2**62)),
                              ("packed source", snapshot("broken")), ("sources", snapshot(extra='sources:"["')),
                              ("directory", None)):
            with self.subTest(cause=cause):
                path.unlink(missing_ok=True)
                if broken is None:
                    path.mkdir()
                else:
                    path.write_bytes(broken)
                self.start()
                try:
                    self.assertIn("STORAGE", self.query(full))
                    self.assertIn("STORAGE", self.query(dataset))
                    self.assertIn("STORAGE", self.query('read_dataset {dataset:"instances"}'))
                    self.assertIn("STORAGE", self.query("watch_foundry {}"))
                    self.assertIn('fields: "hud"', self.query("watch_player {view:HUD}"))
                finally:
                    self.stop()
                    if broken is None:
                        path.rmdir()

        path.write_bytes(saved[:3])
        self.start()
        self.assertIn("STORAGE", self.query(dataset))
        self.assertIn("STORAGE", self.query(full))
        path.write_bytes(saved)
        deadline = time.monotonic() + 5
        while "STORAGE" in (reply := self.query(dataset)):
            self.assertLess(time.monotonic(), deadline, reply)
            time.sleep(0.05)
        self.assertIn("PlayerLevel", reply)
        self.assertEqual(self.cli("player")["data"]["inventory"]["raw"]["PlayerLevel"], 7)

    def block_player_flush(self):
        def publish(level):
            http = payload({"raw": {"PlayerLevel": level}})
            self.assertIn("published: true", self.query(f'''observe_stock {{
                sequence:1 baseline:1 inventory_source:"{http}"
            }}''', self.game))

        self.report_account(11)
        publish(7)
        self.game.close()
        self.assertEqual(self.cli("player")["data"]["account"], {"archimedea_seed": 11})
        # A directory blocks atomic replacement even when running as root.
        path = self.root / "warframe/inventory.pb"
        previous = path.rename(path.with_suffix(".previous"))
        path.mkdir()
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))
        publish(8)
        self.report_account(22)
        self.game.close()
        self.assertIn("STORAGE", self.query('read_dataset {dataset:"player" fields:"data"}'))
        self.assertIn("STORAGE", self.query("watch_player {view:FULL}"))
        return path, previous

    def test_failed_player_flush_retries_only_the_latest_complete_pair(self):
        path, previous = self.block_player_flush()
        path.rmdir()
        previous.replace(path)
        deadline = time.monotonic() + 5
        while "STORAGE" in (reply := self.query("watch_player {view:FULL}")):
            self.assertLess(time.monotonic(), deadline, reply)
            time.sleep(0.05)
        self.assertIn("json:", reply)
        saved = self.cli("player")
        self.assertFalse(saved["live"])
        self.assertEqual(saved["data"]["account"], {"archimedea_seed": 22})
        self.assertEqual(saved["data"]["inventory"]["raw"], {"PlayerLevel": 8})
        stored = archived_sources(path)
        self.assertEqual(stored["sources"], {"account": {"archimedea_seed": 22}})
        self.assertEqual(stored["inventory_source"]["raw"], {"PlayerLevel": 8})

    def test_failed_player_flush_blocks_older_account_across_restart(self):
        path, previous = self.block_player_flush()
        self.stop()
        path.rmdir()
        previous.replace(path)
        self.start()
        self.assertIn("STORAGE", self.query('read_dataset {dataset:"player" fields:"data"}'))
        self.assertIn("STORAGE", self.query("watch_player {view:FULL}"))
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))
        self.report_account(33)
        http = payload({"raw": {"PlayerLevel": 9}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', self.game))
        self.game.close()
        saved = self.cli("player")
        self.assertEqual(saved["data"]["account"], {"archimedea_seed": 33})
        self.assertEqual(saved["data"]["inventory"]["raw"], {"PlayerLevel": 9})
        self.stop()
        self.start()
        self.assertEqual(self.cli("player")["data"], saved["data"])

    def test_raw_member_paths_keep_types_after_restart(self):
        envelope = {"raw": {"Future": [{"Flags": [{"Value": False}]},
                                        {"Flags": [{"Value": True}], "Names": ["one", "two"]}]}}
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{payload(envelope)}"
        }}''', self.game))
        self.game.close()
        self.stop()
        self.start()
        fields = "data.raw.Future.Flags.Value,data.raw.Future.1.Names.*,data.raw.Future.0.Flags.0.Value"
        def rows(expr):
            return self.cli("player", "source=inventory_http " + expr, "--fields", fields)["rows"]
        self.assertEqual(rows("data.raw.Future.Flags.Value=true"),
                         [{"data.raw.Future.Flags.Value": [False, True],
                           "data.raw.Future.1.Names.*": ["one", "two"], "data.raw.Future.0.Flags.0.Value": False}])
        self.assertEqual(rows("data.raw.Future.Flags.Value!=false"), [])


class PlayerCatalog(LocalFeed, PlayerClient, unittest.TestCase):
    def restart(self):
        self.stop()
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}",
                        NO_PROXY="127.0.0.1"):
            self.start()

    def test_labels_are_local_searchable_and_revision_bound(self):
        raw = {
            "Missions": [{"Tag": "solnode1"}, {"Tag": "SolNode801"}, {"Tag": "Unknown"}],
            "Suits": [{"ItemId": "a", "ItemType": "/ITEM", "Configs": [{}, {"Name": "Daily"}]},
                      {"ItemId": "b", "ItemType": "/item", "ItemName": "Custom"}],
            "MiscItems": [{"ItemType": "/StoreItems/blade", "ItemCount": 2}],
            "RawUpgrades": [{"ItemType": "/mod", "ItemCount": 1}],
        }
        source = payload({"raw": raw})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{source}"
        }}''', self.game))

        def names(expr, *args):
            result = self.cli("query", "player", expr, "--fields", "name", "--order", "name", *args)
            return [row["name"] for row in result["rows"]]

        self.assertEqual(names("type=player_equipment id=a"), ["/ITEM"])
        self.feed.responses["/solNodes.json"] = (200, {"SolNode1": dict(value="Pago (Kuva Fortress)", type="Spy")})
        self.feed.items["Enemy.json"] = []
        self.feed.items["Arcanes.json"] = []
        self.feed.mod_release.set()
        self.cli("refresh", "nodes")
        self.cli("refresh", "wfcd")
        self.assertEqual(names("type=player_equipment id=a"), ["First Prime"])
        page = self.query('read_dataset {dataset:"player" fields:"name" limit:1}')
        mark = re.search(r"cursor \{([^}]+)\}", page)[1]
        index = "".join(f"Export{part}_en.json!v1\r\n" for part in ("Recipes", *PARTS))
        self.feed.responses[INDEX] = (200, lzma.compress(index.encode(), format=lzma.FORMAT_ALONE))
        for part in PARTS:
            key = "Export" + part
            row = (dict(uniqueName="/item", name="Atlas") if part == "Warframes"
                   else dict(uniqueName="/" + part, name=part))
            self.feed.responses[MANIFEST + key + "_en.json!v1"] = (200, {key: [row]})
        self.cli("query", "codex", "id=/item")
        self.assertEqual(names("type=player_equipment id=a"), ["Atlas"])
        # Publish the same manifest for the offline reader, without downloading the partition again.
        self.cli("refresh", "warframes")
        self.assertIn("CONFLICT", self.query(
            f'read_dataset {{dataset:"player" fields:"name" offset:1 expected {{{mark}}} }}'))

        for live in (True, False):
            if not live:
                self.restart()
            with self.subTest(live=live):
                before = len(self.feed.requests)
                self.assertEqual(names("type=player_mission name~Pago"), ["Pago (Kuva Fortress)"])
                self.assertEqual(names("type=player_mission Onslaught"), ["Sanctuary Onslaught"])
                self.assertEqual(names("type=player_mission tag=Unknown"), ["Unknown"])
                self.assertEqual(names("type=player_equipment"), ["Atlas", "Custom"])
                self.assertEqual(names("type=player_config"), ["Atlas", "Daily"])
                self.assertEqual(names("type=player_stack"), ["Blade"])
                self.assertEqual(names("type=player_upgrade"), ["Example Mod"])
                self.assertEqual(names("collection=Suits data.ItemId=a", "--view", "raw"), ["/ITEM"])
                self.assertEqual(self.cli("player")["data"]["inventory"]["raw"], raw)
                self.assertEqual(self.feed.requests[before:], [])

        self.stop()
        path = self.root / "warframe/exports/ExportWarframes"
        path.write_bytes(path.read_bytes().replace(b"Atlas", b"Wrong"))
        self.restart()
        before = len(self.feed.requests)
        self.assertEqual(names("type=player_equipment"), ["Custom", "First Prime"])
        self.assertEqual(self.feed.requests[before:], [])


    def test_local_names_keep_partition_order_and_skip_damaged_files(self):
        self.feed.items["Enemy.json"] = []
        self.feed.items["Arcanes.json"] = []
        self.feed.items["Resources.json"] = [dict(uniqueName="/BLADE", name="Second")]
        self.feed.mod_release.set()
        self.cli("refresh", "wfcd")
        source = payload({"raw": {"MiscItems": [{"ItemType": "/blade", "ItemCount": 1}]}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{source}"
        }}''', self.game))

        def label():
            return self.cli("query", "player", "type=player_stack", "--fields", "name")["rows"]

        self.assertEqual(label(), [{"name": "Blade"}])
        self.stop()
        (self.root / "warframe/items/Components.json").write_bytes(b"[]")
        self.restart()
        before = len(self.feed.requests)
        self.assertEqual(label(), [{"name": "Second"}])
        self.assertEqual(self.feed.requests[before:], [])

    def test_concurrent_readers_share_a_checked_baseline_across_native_updates(self):
        http = payload({"raw": {"Marker": "kept", "access_token": "never-save"}, "sync": "a"})
        for sequence in (1, 2):
            change = f'inventory_source:"{http}"' if sequence == 1 else ""
            native = payload({"sync": "a", "fields": {"Progress": sequence, "cookie": "never-save"}})
            self.assertIn("published: true", self.query(f'''observe_stock {{
                sequence:{sequence} baseline:1 {change} native_source:"{native}"
            }}''', self.game))
            readers = [self.connect() for _ in range(4)]
            for reader in readers:
                reader.sendall(n.encode("watch_player {view:FULL}"))
            for reader in readers:
                response = n.receive(reader)
                self.assertNotIn("never-save", response)
                encoded = next(line.strip()[6:] for line in response.splitlines() if line.strip().startswith("json: "))
                data = json.loads(json.loads(encoded))
                self.assertEqual(data["inventory"]["raw"], {"Marker": "kept", "Progress": sequence})

        self.stop()
        documents = archived_sources(self.root / "warframe/inventory.pb")
        self.assertNotIn("never-save", json.dumps(documents))
        self.restart()
        saved = self.cli("player")
        self.assertNotIn("never-save", json.dumps(saved))
        self.assertEqual(saved["data"]["inventory"]["raw"], {"Marker": "kept", "Progress": 2})


if __name__ == "__main__":
    unittest.main(argv=[__file__])
