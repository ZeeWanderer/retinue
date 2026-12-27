"""Public reference queries share source releases, not private leases."""
import json
import lzma
import os
import re
import select
import subprocess
import unittest
from unittest.mock import patch

import notifications as n
from feed import LocalFeed, ROOT

INDEX = "/PublicExport/index_en.txt.lzma"
MANIFEST = "/PublicExport/Manifest/"
PARTS = ("Weapons", "Warframes", "Resources", "Gear", "Keys", "RelicArcane", "Customs",
         "Flavour", "Regions", "Sentinels", "Drones")


class Reference(LocalFeed, n.Harness, unittest.TestCase):
    def restart(self):
        self.stop()
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}",
                        NO_PROXY="127.0.0.1"):
            self.start()

    def exports(self, changed=None):
        names = []
        for part in PARTS:
            key = "Export" + part
            release = "b" if part == changed else "a"
            name = f"{key}_en.json!00_ab+cd+{release}"
            names.append(name)
            rows = [dict(uniqueName="/" + part, name=part + " " + release, description="Example")]
            if part == "Weapons":
                rows.append(dict(uniqueName="/rare", name="Hidden", excludeFromCodex=True, masteryReq=0))
                rows.append(dict(uniqueName="/shared", name="First", productCategory="Pistols", codexSecret=True))
            elif part == "Sentinels":
                rows.append(dict(uniqueName="/shared", name="Second"))
            self.feed.responses[MANIFEST + name] = (200, {key: rows})
        data = "\r\n".join(reversed(names)) + "\r\nExportRecipes_en.json!v1\r\n"
        self.feed.responses[INDEX] = (200, lzma.compress(data.encode(), format=lzma.FORMAT_ALONE))

    def page(self, *args):
        result = subprocess.run([n.client, "--json", "--socket", self.path, "warframe", "query", *args],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def watch_current(self, operation):
        peer = self.connect()
        first = self.query(operation + " {}", peer)
        epoch, revision = re.search(r"epoch: (\d+)\s+revision: (\d+)", first).groups()
        peer.sendall(n.encode(f"{operation} {{ applied {{ epoch:{epoch} revision:{revision} }} }}"))
        return peer

    def refresh(self, source):
        raw = subprocess.check_output([n.client, "--json", "--socket", self.path, "warframe", "refresh", source],
                                      timeout=5)
        self.assertEqual(json.loads(raw), dict(refreshed=source))

    def test_recipe_refresh_joins_index_and_revalidates_active_views(self):
        self.exports()
        initial = self.page("codex")
        watch = self.watch_current("watch_foundry")
        self.refresh("recipes")
        self.assertFalse(select.select([watch], [], [], 0.05)[0])
        self.exports("Weapons")
        recipe = MANIFEST + "ExportRecipes_en.json!v1"
        self.feed.responses[recipe] = (200, dict(ExportRecipes=[
            dict(uniqueName="/new_bp", resultType="/new", ingredients=[])]))
        self.refresh("recipes")
        self.assertIn("/new_bp", n.receive(watch))
        self.assertEqual(self.feed.requests.count(INDEX), 3)
        self.assertEqual(self.feed.requests.count(recipe), 3)
        before = len(self.feed.requests)
        page = self.page("codex")
        self.assertNotEqual(initial["revision"], page["revision"])
        self.assertEqual(self.feed.requests[before:], [MANIFEST + "ExportWeapons_en.json!00_ab+cd+b"])
        self.feed.responses[recipe] = (200, dict(ExportRecipes=[{}]))
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_RECIPES}"))
        self.assertIn("/new_bp", self.query("watch_foundry {}"))
        self.assertEqual(self.page("codex")["revision"], page["revision"])

    def test_community_refresh_rebinds_only_changed_public_files(self):
        self.feed.items["Enemy.json"] = [dict(uniqueName="/a", name="Unit A")]
        self.assertEqual(self.page("enemies", "--fields", "name")["rows"], [dict(name="Unit A")])
        watch = self.watch_current("watch_arsenal")
        self.feed.items["Enemy.json"][0]["name"] = "Revised"
        self.feed.items["Warframes.json"][0]["name"] = "Updated Prime"
        self.refresh("community")
        self.assertIn("Updated Prime", n.receive(watch))
        self.assertEqual(self.feed.requests.count(ROOT + "Enemy.json"), 1)
        self.assertEqual(self.page("enemies", "--fields", "name")["rows"], [dict(name="Revised")])
        self.assertEqual(self.feed.requests.count(ROOT + "Enemy.json"), 2)
        self.assertEqual(self.feed.requests.count(ROOT + "Components.json"), 1)
        self.assertEqual(self.feed.requests.count(ROOT + "Warframes.json"), 2)
        self.feed.responses["/latest"] = (200, dict(name="@wfcd/items", version="bogus/../path"))
        for _ in range(2):
            self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_COMMUNITY}"))
        self.assertEqual(self.feed.requests.count("/latest"), 3)
        self.assertEqual(self.page("enemies", "--fields", "name")["rows"], [dict(name="Revised")])

    def test_refresh_cannot_select_a_url_or_an_unknown_source(self):
        for field in ("", "source:0", "source:99"):
            self.assertIn("INVALID", self.query("refresh_knowledge {" + field + "}"))
        result = subprocess.run([n.client, "--socket", self.path, "warframe", "refresh", self.path],
                                capture_output=True, timeout=3)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.feed.requests, [])

    def test_catalog_identity_visibility_and_incremental_disk_load(self):
        self.full_exports()
        visible = self.page("codex")
        self.assertEqual(visible["total"], len(PARTS) + 1)
        self.assertNotIn("/rare", [entry["id"] for entry in visible["rows"]])
        shared = self.page("codex", "category:Pistols", "--fields", "name,secret,mastery")
        self.assertEqual(shared["rows"], [dict(name="First", secret=True, mastery=None)])
        hidden = self.page("items", "excluded:true", "--fields", "id,mastery")
        self.assertEqual(hidden["rows"], [dict(id="/rare", mastery=0)])
        self.assertNotEqual(hidden["revision"], visible["revision"])
        self.assertEqual(self.feed.requests.count(INDEX), 1)
        self.assertEqual(len(self.feed.requests), len(PARTS) + 3)
        self.assertEqual(self.page("recipes")["total"], 3)
        self.assertEqual(len(self.feed.requests), len(PARTS) + 3)

        self.stop()
        path = self.root / "warframe/exports/ExportGear"
        data = path.read_bytes()
        path.write_bytes(data.replace(b"Example", b"Damaged"))
        self.full_exports(changed="Drones")
        self.feed.requests.clear()
        self.restart()
        self.assertEqual(self.page("items")["revision"], hidden["revision"])
        updated = self.page("codex")
        self.assertNotEqual(updated["revision"], visible["revision"])
        self.assertIn("Drones b", [entry["name"] for entry in updated["rows"]])
        self.assertEqual(path.read_bytes(), data)
        self.assertCountEqual(self.feed.requests, [INDEX, MANIFEST + "ExportGear_en.json!00_ab+cd+a",
                                                   MANIFEST + "ExportDrones_en.json!00_ab+cd+b"])

    def test_incomplete_catalog_is_not_a_partial_success(self):
        self.exports()
        self.feed.responses[MANIFEST + "ExportGear_en.json!00_ab+cd+a"] = (200, {"Other": []})
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"codex"}'))
        self.assertFalse((self.root / "warframe/exports/ExportGear").exists())

    def test_manifest_cannot_escape_the_fixed_origin_or_partition(self):
        body = b"ExportWeapons_en.json!bad/../route\r\nExportRecipes_en.json!v1\r\n"
        self.feed.responses[INDEX] = (200, lzma.compress(body, format=lzma.FORMAT_ALONE))
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"items"}'))
        self.assertEqual(self.feed.requests, [INDEX])

    def test_reverse_drops_and_enemies_share_one_typed_source(self):
        drop = dict(location="First Mod", chance=0.125, rarity="Rare", type="Mods")
        self.feed.items["Enemy.json"] = [
            dict(uniqueName="/a", name="Unit A", type="Corpus", health=42, shield=0,
                 resistances=[dict(type="Flesh"), dict(type="Flesh")],
                 drops=[drop, drop, dict(location="Unknown", chance=None)]),
            dict(uniqueName="/b", name="Unit B", faction="Corpus", armor=3,
                 drops=[{**drop, "chance": 0.7}])]
        drops = self.page("drops", 'item="First Mod" chance>0.1', "--order", "chance", "--desc",
                          "--fields", "enemy_id,chance")
        self.assertEqual(drops["rows"], [dict(enemy_id="/b", chance=0.7), dict(enemy_id="/a", chance=0.125)])
        enemies = self.page("enemies", "faction:Corpus shield=0", "--fields", "id,armor,drops,resistances")
        self.assertEqual(enemies["rows"], [dict(id="/a", armor=None, drops=1, resistances="Flesh")])
        self.assertEqual(self.page("enemies", "name:Uni resistances:les dropCount=1")["total"], 1)
        self.assertEqual(self.page("enemies", "faction:Corp")["total"], 0)
        self.assertEqual(self.page("drops", "item:First enemy:Uni")["total"], 2)
        self.assertEqual(enemies["revision"], drops["revision"])
        self.assertEqual(self.feed.requests, ["/latest", ROOT + "?meta", ROOT + "Enemy.json"])

    def test_default_knowledge_pages_sort_before_projection(self):
        drop = dict(location="Shard", chance=0.1)
        self.feed.items["Enemy.json"] = [
            dict(uniqueName="/a", name="Zulu", drops=[drop, dict(location="Alloy", chance=0.2)]),
            dict(uniqueName="/b", name="alpha", drops=[drop])]
        self.assertEqual(self.page("enemies", "--fields", "id", "--limit", "1")["rows"], [dict(id="/b")])
        self.assertEqual(self.page("drops", "--fields", "item,enemy_id")["rows"],
                         [dict(item="Alloy", enemy_id="/a"), dict(item="Shard", enemy_id="/b"),
                          dict(item="Shard", enemy_id="/a")])

    def test_missing_and_secondary_order(self):
        self.feed.items["Enemy.json"] = [
            dict(uniqueName="/a", name="A", type="Corpus", armor=0),
            dict(uniqueName="/b", name="B", type="Corpus"),
            dict(uniqueName="/c", name="C", type="Corpus", armor=3),
            dict(uniqueName="/d", name="D", type="null", armor=1)]
        fields = ["--fields", "name"]
        self.assertEqual(self.page("enemies", "armor=null", *fields)["rows"], [{"name": "B"}])
        self.assertEqual(self.page("enemies", "armor!=null")["total"], 3)
        self.assertEqual(self.page("enemies", 'faction="null"', *fields)["rows"], [{"name": "D"}])
        self.assertEqual(self.page("enemies", "faction=null")["total"], 0)
        rows = self.page("enemies", "--order", "faction,-armor", *fields)["rows"]
        self.assertEqual([e["name"] for e in rows], ["C", "A", "B", "D"])
        for bad in ("name,-name", "name,", ",name", "name,nope", "id,armor,name,health,shield"):
            self.assertIn("INVALID", self.query('read_dataset {dataset:"enemies" order:"' + bad + '"}'))

    def test_enemy_integrity_and_probability(self):
        self.feed.items["Enemy.json"] = [dict(uniqueName="/a", name="A", drops=[dict(location="B", chance=2)])]
        self.feed.corrupt = ROOT + "Enemy.json"
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"drops"}'))
        self.assertFalse((self.root / "warframe/items/Enemy.json").exists())
        del self.feed.corrupt
        self.restart()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"drops"}'))

    def test_default_and_all_are_explicit_sets_not_every_registered_table(self):
        self.full_exports()
        self.feed.mod_release.set()
        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[]))
        public = ["world", "mods", "items", "codex", "enemies", "drops"]
        results = self.page()["results"]
        self.assertEqual([r["dataset"] for r in results], public)
        indexed = {r["dataset"]: r for r in results}
        self.assertIn("error", indexed["enemies"])
        self.assertIn("rows", indexed["mods"])
        self.assertTrue(indexed["items"]["total"])
        everything = self.page("all", "--limit", "1")["results"]
        self.assertEqual([r["dataset"] for r in everything],
                         public + ["player", "market", "diagnostics", "incidents", "captures", "logs"])
        self.assertTrue(all(len(r.get("rows", [])) <= 1 for r in everything))
        self.assertEqual(next(r for r in everything if r["dataset"] == "captures")["rows"][0]["source"], "game_metadata")

    def test_resolution_audits_the_current_snapshot_and_not_previous_failures(self):
        from foundry import attach
        owner = self.connect()
        attach(owner)
        self.feed.items["Primary.json"] = [dict(uniqueName="/gun", name="Rifle")]
        def publish(sequence, paths):
            rows = "".join('equipment { item:"' + path + '" owned:1 } ' for path in paths)
            body = f'observe_stock {{ sequence:{sequence} baseline:{sequence} ' + rows + 'profile { name:"Pilot" } }'
            self.assertIn("published: true", self.query(body, owner))

        publish(1, ["/item", "/missing", "/gun"])
        first = self.page("diagnostics", "--order", "identity,kind")
        self.assertEqual([(r["identity"], r["kind"]) for r in first["rows"]],
                         [("/gun", "asset"), ("/missing", "asset"), ("/missing", "friendly_name")])
        self.assertEqual(self.page("diagnostics", "name=Rifle")["rows"][0]["identity"], "/gun")
        publish(2, ["/item"])
        latest = self.page("diagnostics")
        self.assertNotEqual(first["revision"], latest["revision"])
        self.assertEqual(latest["rows"], [])


    def test_vendor_names_use_item_and_mod_catalogs_without_replacing_the_item_key(self):
        self.feed.mod_release.set()
        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[], VoidTraders=[
            dict(Manifest=[dict(ItemType="/StoreItems/item", PrimePrice=100),
                           dict(ItemType="/mod", RegularPrice=500)])]))
        table = self.page("baro-items", "--fields", "name,item")
        self.assertEqual(table["rows"], [dict(name="First Prime", item="/StoreItems/item"),
                                         dict(name="Example Mod", item="/mod")])
        self.assertEqual(self.feed.requests.count("/worldState.php"), 1)

    def test_private_archimedea_reproduces_draws_from_live_and_saved_sources(self):
        from foundry import attach
        from player import payload

        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[], Conquests=[
            dict(Type="CT_LAB", RandomSeed=100, Missions=[dict(
                missionType="MT_ARTIFACT", difficulties=[
                    dict(type="CD_NORMAL", risks=["ShieldedFoes"]),
                    dict(type="CD_HARD", risks=["ShieldedFoes", "Quicksand"])])]),
            dict(Type="CT_HEX", RandomSeed=100, ForcedLoadouts=dict(
                Suits=["f1", dict(ItemType="/item")], melees=["f1", "f2", "f3"])),
            dict(Type="NO_SEED"), dict(Type="NARROW", RandomSeed=2147483625)]))

        def choices(expr):
            return self.page("archimedea-loadouts", expr, "--fields",
                             "type,category,item,name,source,owned,status,effective_seed,offline,warning,build")["rows"]

        self.assertEqual(choices("type=CT_LAB")[0]["status"], "missing_inventory")
        self.assertEqual(self.page("archimedea", "type=CT_LAB")["rows"][0]["seed"], 100)
        weekly = "archimedea-personal"
        expr = "archimedea=Deep mission=Disruption elite-risk~Quick seed=100 warframe~o1 loadout-status=ready"
        self.assertEqual(self.page(weekly, expr)["rows"], [])
        status, = self.page(weekly, "type=CT_LAB")["rows"]
        self.assertEqual(status["loadout_status"], "missing_inventory")
        self.assertIsNone(status["loadouts"])
        owner = self.connect()
        self.assertIn("game_lease", attach(owner))
        key = "a" * 64
        pools = " ".join(f'{group}:"{item}"' for group in ("suits", "primaries", "secondaries", "melees")
                         for item in ("a", "b", "c", "d"))
        pools += ' owned_suits:"variant" owned_suits:"o2" suit_aliases {source:"variant" canonical:"o1"}'
        pools += ' owned_weapons:"o1" owned_weapons:"o2" owned_weapons:"alt"'
        report = dict(account=dict(archimedea_seed=23, equipment_build=key))
        self.query('report_health { build:"test" player_sources:' + json.dumps(json.dumps(report)) + ' }', owner)
        pair = [dict(ItemType="alt", mAltWeaponModeId="not a standalone weapon"),
                dict(ItemType="o1"), dict(ItemType="o1"), dict(ItemType="o2")]
        data = dict(Suits=[dict(ItemType="o2")], LongGuns=pair, Pistols=pair, Melee=pair)
        http = payload(dict(raw=data, sync={"$oid": "sync"}))
        native = payload(dict(fields=dict(Suits=[dict(ItemType="variant"), dict(ItemType="o2")]), sync="sync"))
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 profile {{name:"Pilot" level:7}} equipment {{item:"variant"}}
            inventory_source:"{http}" native_source:"{native}"
        }}''', owner))
        self.assertEqual(choices("type=CT_LAB")[0]["status"], "missing_account_seed")
        self.assertIn("receipt", self.query(f'observe_rotation {{build:"{key}" seed:23}}', owner))
        self.assertEqual(choices("type=CT_LAB")[0]["status"], "missing_equipment_pools")
        self.assertIn("receipt", self.query(f'observe_rotation {{build:"{key}" seed:23 pools {{build:"{key}" '
                                             + pools + '}}', owner))
        rows = choices("type=CT_LAB")
        self.assertEqual(len(rows), 12)
        for category in ("suits", "primaries", "secondaries", "melees"):
            group = [row for row in rows if row["category"] == category]
            self.assertEqual([row["item"] for row in group], ["o1", "c", "a"])
            self.assertEqual([row["source"] for row in group], ["owned", "catalog", "catalog"])
            self.assertEqual([row["owned"] for row in group], [True, False, False])
        self.assertTrue(all(row["effective_seed"] == 123 and not row["offline"] and
                            row["warning"] is None and row["build"] == key for row in rows))
        forced = choices("type=CT_HEX category=suits")
        self.assertEqual([r["item"] for r in forced], ["o1", "f1", "/item"])
        self.assertEqual(forced[-1]["name"], "First Prime")
        self.assertEqual([r["source"] for r in choices("type=CT_HEX category=melees")], ["forced"] * 3)
        self.assertEqual(choices("type=NO_SEED")[0]["status"], "missing_worldstate_seed")
        signed = choices("type=NARROW category=suits")
        self.assertEqual(signed[0]["effective_seed"], -2147483648)
        self.assertEqual([r["item"] for r in signed], ["o1", "a", "b"])
        combined, = self.page(weekly, expr, "--fields", "loadouts,loadout_seed,suits,offline")["rows"]
        self.assertEqual(combined["loadout_seed"], 123)
        self.assertIn("o1 [owned]", combined["suits"])
        self.assertIn("primaries: o1 [owned]", combined["loadouts"])
        self.assertFalse(combined["offline"])
        self.assertEqual(self.page(weekly, expr + " warframe~First")["rows"], [])
        self.assertEqual(self.page(weekly, 'archimedea=Temporal warframe~First')["total"], 1)
        owner.close()
        self.assertEqual(choices("type=CT_LAB"), [dict(row, offline=True) for row in rows])
        self.restart()
        self.assertIn("EXPIRED", self.query("read_rotation {}"))
        self.assertEqual(choices("type=CT_LAB"), [dict(row, offline=True) for row in rows])
        watched = subprocess.check_output([n.client, "--json", "--socket", self.path, "warframe", "watch",
                                           "--once", weekly + ":" + expr, "archimedea-loadouts:type=CT_LAB",
                                           "archimedea:type=CT_LAB"], timeout=6)
        personal, items, public = json.loads(watched)["specs"]
        self.assertTrue(personal["rows"][0]["offline"])
        self.assertEqual(personal["rows"][0]["loadouts"], combined["loadouts"])
        self.assertEqual(len(items["rows"]), 12)
        self.assertNotIn("loadouts", public["rows"][0])
        for key in ("world_revision", "as_of_ms"):
            self.assertEqual(len({spec[key] for spec in [personal, items, public]}), 1)
        next_owner = self.connect()
        self.assertIn("game_lease", attach(next_owner))
        self.assertEqual(choices("type=CT_LAB")[0]["status"], "missing_inventory")

    def test_alert_materials_share_only_required_arsenal_partitions_and_follow_refresh(self):
        self.feed.items["Misc.json"] = [dict(uniqueName="/adapter", name="Primary Arcane Adapter")]
        self.feed.items["Resources.json"] = [dict(uniqueName="/token", name="Alliance Card")]
        reward = dict(countedItems=[dict(ItemType="/StoreItems/adapter", ItemCount=1),
                                    dict(ItemType="/token", ItemCount=3)])
        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[], Alerts=[
            dict(MissionInfo=dict(missionType="MT_ARTIFACT", missionReward=reward))]))
        first = self.page("alerts")
        row, = first["rows"]
        self.assertEqual(row["reward_text"], "Primary Arcane Adapter x1 | Alliance Card x3")
        self.assertEqual(row["reward"], reward)
        self.assertCountEqual([r[len(ROOT):] for r in self.feed.requests if r.startswith(ROOT)],
                              ["?meta", "Misc.json", "Resources.json"])
        self.assertIn("First Prime", self.query("watch_arsenal {}"))
        self.feed.items["Resources.json"][0]["name"] = "Alliance Ace Card"
        self.refresh("community")
        second = self.page("alerts")
        self.assertNotEqual(first["revision"], second["revision"])
        self.assertIn("Alliance Ace Card x3", second["rows"][0]["reward_text"])
        self.assertEqual(self.feed.requests.count(ROOT + "Misc.json"), 1)
        self.assertEqual(self.feed.requests.count(ROOT + "Resources.json"), 2)


    def test_resolution_survives_restart_and_unavailable_catalog_without_crossing_observations(self):
        from foundry import attach
        owner = self.connect()
        attach(owner)

        def publish(seq, path, pilot="Pilot"):
            request = f'''observe_stock {{
                sequence:{seq} baseline:{seq} profile {{name:"{pilot}"}}
                equipment {{item:"{path}" owned:1}}
                instances_observed:true instances {{id:"private-gear" item:"{path}" collection:"Suits"}}
            }}'''
            self.assertIn("published: true", self.query(request, owner))

        columns = "identity,kind,scope,count,first_seen,last_seen,catalog_revision"
        publish(1, "/unlisted")
        first = self.page("diagnostics", "--fields", columns)
        self.assertEqual({(r["kind"], r["scope"]) for r in first["rows"]},
                         {(kind, scope) for kind in ("friendly_name", "asset") for scope in ("inventory", "build")})
        self.assertNotIn("private-gear", str(first))
        self.assertTrue(all(r["count"] == 1 and r["first_seen"] == r["last_seen"] for r in first["rows"]))
        page = ('read_dataset {dataset:"diagnostics" offset:1 limit:1 expected {epoch:%d revision:%d}}'
                % (first["epoch"], first["revision"]))
        self.assertIn("total: 4", self.query(page))
        self.assertEqual(self.page("diagnostics", "--fields", columns), first)
        publish(2, "/unlisted")
        self.assertIn("CONFLICT", self.query(page))
        updated = self.page("diagnostics", "count>1", "--order=-count", "--fields", columns)
        self.assertEqual(len(updated["rows"]), 4)
        for old, new in zip(first["rows"], updated["rows"]):
            self.assertEqual(new["count"], 2)
            self.assertEqual(new["first_seen"], old["first_seen"])
            self.assertGreater(new["last_seen"], old["last_seen"])
        self.restart()
        self.assertEqual(self.page("diagnostics", "--fields", columns)["rows"], updated["rows"])
        self.stop()
        (self.root / "warframe/items").rename(self.root / "previous-catalog")
        self.feed.responses["/latest"] = (503, {})
        self.restart()
        outage = self.page("diagnostics", "--fields", columns)
        self.assertGreater(outage["stale_observed_ms"], 0)
        self.assertEqual([r for r in outage["rows"] if r["kind"] != "source_health"], updated["rows"])
        self.assertEqual(outage["total"], 5)
        owner = self.connect()
        attach(owner)
        publish(1, "/unlisted", "Other")
        other = self.page("diagnostics")
        self.assertNotIn("stale_observed_ms", other)
        self.assertEqual([r["kind"] for r in other["rows"]], ["source_health"])
        del self.feed.responses["/latest"]
        # A failed catalog read backs off. No forced refresh may bypass the cooldown.
        requests = self.feed.requests.count("/latest")
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_COMMUNITY}"))
        self.assertEqual(self.feed.requests.count("/latest"), requests)
        self.restart()
        recovered = self.page("diagnostics", "--fields", columns)
        self.assertNotIn("stale_observed_ms", recovered)
        self.assertEqual([r["count"] for r in recovered["rows"]], [1] * 4)
        owner = self.connect()
        attach(owner)
        publish(1, "/item", "Other")
        self.assertEqual(self.page("diagnostics")["rows"], [])
        self.restart()
        self.assertEqual(self.page("diagnostics")["rows"], [])


    def full_exports(self, changed=None):
        self.exports(changed)
        index = lzma.decompress(self.feed.responses[INDEX][1])
        for key, row in [
                ("ExportUpgrades", dict(uniqueName="/mod")),
                ("ExportFusionBundles", dict(uniqueName="/fusion")),
                ("ExportSortieRewards", dict(rewardName="/reward")),
                ("Manifest", dict(uniqueName="/item", textureLocation="/asset"))]:
            name = ("ExportManifest" if key == "Manifest" else key + "_en") + ".json!r1"
            index += (name + "\r\n").encode()
            self.feed.responses[MANIFEST + name] = (200, {key: [row]})
        self.feed.responses[INDEX] = (200, lzma.compress(index, format=lzma.FORMAT_ALONE))

    def test_managed_source_selection_and_codex_merge(self):
        self.full_exports()
        robots = MANIFEST + "ExportSentinels_en.json!00_ab+cd+a"
        shared = self.feed.responses[robots][1]["ExportSentinels"][1]
        shared.update(description="Added detail", masteryReq=0, totalDamage=64, productCategory="Sentinels")
        only = self.page("items", "file=ExportSentinels_en.json", "--export-file", "ExportSentinels_en.json",
                         "--fields", "id,name")
        self.assertCountEqual(only["rows"], [dict(id="/shared", name="Second"), dict(id="/Sentinels", name="Sentinels a")])
        self.assertEqual(self.feed.requests, [INDEX, robots])
        rows = self.page("codex", "id=/shared file:Sentinels", "--fields",
                         "name,category,product_category,description,mastery,total_damage,file")["rows"]
        self.assertEqual(rows, [dict(name="First", category="Pistols", product_category="Pistols",
                                     description="Added detail", mastery=0, total_damage=64,
                                     file="ExportWeapons_en.json ExportSentinels_en.json")])
        self.assertEqual(self.page("codex", "file=ExportWeapons_en.json id=/shared")["total"], 1)
        self.assertEqual(self.page("codex", "excluded=true")["total"], 0)
        requests = list(self.feed.requests)
        self.assertEqual(self.page("codex", "excluded=true", "--include-excluded", "--fields", "id")["rows"],
                         [dict(id="/rare")])
        self.assertEqual(self.feed.requests, requests)
        self.assertEqual(self.page("items", "productCategory=Weapons")["total"], 0)
        self.assertGreater(self.page("items", "category=Weapons")["total"], 0)
        first = self.page("items", "--fields", "name", "--limit", "1")
        self.assertTrue(first["rows"][0]["name"])
        self.assertEqual(self.page("items", "--order", "num"), self.page("items", "--order", "result_count"))

    def test_managed_items_preserve_source_rows_and_recipe_details(self):
        self.full_exports()
        recipe = MANIFEST + "ExportRecipes_en.json!v1"
        self.feed.responses[recipe] = (200, dict(ExportRecipes=[
            dict(uniqueName="/bp", resultType="/gun", buildTime=600, buildPrice=0, skipBuildTimePrice=5,
                 num=2, consumeOnUse=False, secretIngredients=[], ingredients=[
                     dict(ItemType="/metal", ItemCount=1), dict(ItemType="/metal", ItemCount=2)]),
            dict(uniqueName="/other", resultType="/kit", ingredients=[])]))
        frames = MANIFEST + "ExportWarframes_en.json!00_ab+cd+a"
        self.feed.responses[frames][1]["ExportWarframes"].append(dict(uniqueName="/shared", name="Another"))
        fields = "build_time,build_price,skip_build_time_price,result_count,consume_on_use," \
                 "ingredients_count,secret_ingredients_count"
        details = dict(build_time=600, build_price=0, skip_build_time_price=5, result_count=2,
                       consume_on_use="false", ingredients_count=2, secret_ingredients_count=0)
        page = self.page("items", "file:Recipes buildTime>300 num=2", "--fields", "id,result_type," + fields)
        self.assertEqual(page["rows"], [dict(id="/bp", result_type="/gun", **details)])
        self.assertEqual(self.page("items", "file:Recipes id=/bp", "--fields", "name")["rows"],
                         [dict(name=None)])
        self.assertEqual(self.page("items", "file:SortieRewards", "--fields", "id")["rows"], [dict(id="/reward")])
        self.assertEqual(self.page("items", "id=/shared", "--order", "file", "--fields", "file,name")["rows"],
                         [dict(file="ExportWarframes_en.json", name="Another"),
                          dict(file="ExportWeapons_en.json", name="First")])
        self.assertEqual(self.page("recipes", "id=/bp")["rows"], [dict(id="/bp", result="/gun", ingredients=1)])
        self.assertEqual(self.page("recipes", "build_price=0", "--fields", fields)["rows"], [details])
        self.assertEqual(self.page("recipes", "build_price=null", "--fields",
                                   "id,consume_on_use,secret_ingredients_count")["rows"],
                         [dict(id="/other", consume_on_use=None, secret_ingredients_count=None)])
        self.assertEqual(self.page("ingredients", "--fields", "item,required")["rows"],
                         [dict(item="/metal", required=3)])
        self.assertCountEqual(self.feed.requests, [INDEX, recipe, MANIFEST + "ExportSortieRewards_en.json!r1",
                                                  *(MANIFEST + f"Export{part}_en.json!00_ab+cd+a"
                                                    for part in PARTS[:6])])
        self.assertEqual(self.page("codex", "id=/shared", "--fields", "name")["rows"], [dict(name="First")])
        self.assertFalse(self.page("codex", "file:Recipes|SortieRewards")["rows"])
        self.feed.responses[recipe][1]["ExportRecipes"][0]["buildPrice"] = 50
        self.refresh("recipes")
        updated = self.page("items", "id=/bp", "--fields", "build_price")
        self.assertNotEqual(updated["revision"], page["revision"])
        self.assertEqual(updated["rows"], [dict(build_price=50)])
        self.assertEqual(self.page("recipes", "id=/bp", "--fields", "build_price")["rows"], updated["rows"])
        self.assertEqual(self.feed.requests.count(recipe), 2)

    def test_recipe_details_reopen_the_plain_snapshot_without_a_manifest(self):
        path = self.root / "warframe/ExportRecipes_en.json"
        path.parent.mkdir(exist_ok=True)
        path.write_text(json.dumps(dict(ExportRecipes=[
            dict(uniqueName="/offline", resultType="/gun", ingredients=[], buildTime=0, consumeOnUse=True)])))
        self.assertEqual(self.page("recipes", "build_time=0", "--fields", "id,consume_on_use,build_price")["rows"],
                         [dict(id="/offline", consume_on_use="true", build_price=None)])
        self.assertFalse(self.feed.requests)

    def test_malformed_recipe_from_items_cannot_poison_foundry_cache(self):
        self.full_exports()
        self.feed.responses[MANIFEST + "ExportRecipes_en.json!v1"] = (200, dict(ExportRecipes=[
            dict(uniqueName="/bad", resultType="/gun", ingredients=[dict(ItemType="/metal")])]))
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"items"}'))
        self.assertFalse((self.root / "warframe/exports/ExportRecipes").exists())
        self.assertFalse((self.root / "warframe/ExportRecipes_en.json").exists())
        self.assertEqual(self.page("codex")["total"], len(PARTS) + 1)

    def test_managed_mods_use_official_upgrades_with_matching_community_details(self):
        self.full_exports()
        self.feed.mod_release.set()
        self.feed.items["Mods.json"][0].update(imageName="mod.png", description="Other", type="Other")
        upgrades = MANIFEST + "ExportUpgrades_en.json!r1"
        self.feed.responses[upgrades] = (200, dict(ExportUpgrades=[
            dict(uniqueName="/mod", name="Official", polarity="AP_ATTACK", type="Rifle", rarity="Rare",
                 baseDrain=0, fusionLimit=1, compatName="Gun", description=["More", "damage."],
                 levelStats=[dict(stats=["+10% Damage"]), dict(stats=["+20% Damage", "Final"])]),
            dict(uniqueName="/official", name="Official only", fusionLimit=0)]))
        fields = "name,polarity,type,rarity,base_drain,max_rank,compat,description,effects,max_stats,image"
        page = self.page("mods", "polarity=v effects~10", "--fields", fields)
        self.assertEqual(page["rows"], [dict(name="Official", polarity="AP_ATTACK", type="Rifle", rarity="Rare",
                         base_drain=0, max_rank=1, compat="Gun", description="More damage.",
                         effects="+10% Damage +20% Damage\nFinal", max_stats="+20% Damage\nFinal", image="mod.png")])
        self.assertEqual(self.page("mods", "fusionLimit=0", "--fields", "id")["rows"], [dict(id="/official")])
        self.assertEqual([url for url in self.feed.requests if url.startswith(MANIFEST)], [upgrades])
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)
        exports, _ = self.local_catalogs()
        self.assertEqual(self.page("mods", "--exports-dir", str(exports), "--fields", "name")["rows"],
                         [dict(name="Offline Mod")])
        self.assertEqual(self.page("mods")["revision"], page["revision"])
        self.feed.responses[INDEX] = (503, b"unavailable")
        self.restart()
        self.feed.requests.clear()
        reopened = self.page("mods", "polarity=v effects~10", "--fields", fields)
        self.assertEqual(reopened["rows"], page["rows"])
        self.assertEqual(reopened["revision"], page["revision"])
        self.assertEqual(self.page("mods", "fusionLimit=0", "--fields", "id")["rows"], [dict(id="/official")])
        self.assertEqual(self.feed.requests, [INDEX])
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_UPGRADES}"))

    def test_rejected_upgrade_revision_preserves_the_last_verified_copy(self):
        self.full_exports()
        self.feed.mod_release.set()
        self.feed.responses[MANIFEST + "ExportUpgrades_en.json!r1"][1]["ExportUpgrades"][0]["name"] = "Verified"
        self.refresh("upgrades")
        original = self.feed.responses[INDEX][1]
        changed = lzma.decompress(original).replace(b"ExportUpgrades_en.json!r1", b"ExportUpgrades_en.json!r2")
        self.feed.responses[INDEX] = (200, lzma.compress(changed, format=lzma.FORMAT_ALONE))
        invalid = MANIFEST + "ExportUpgrades_en.json!r2"
        self.feed.responses[invalid] = (200, dict(ExportUpgrades=[{}]))
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("mods", "--fields", "name")["rows"], [dict(name="Example Mod")])
        self.assertIn(invalid, self.feed.requests)
        saved, = (self.root / "warframe/exports").glob("index-*")
        self.assertEqual(saved.read_bytes(), original)

        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.feed.requests.clear()
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_UPGRADES}"))
        self.assertEqual(self.page("mods", "--fields", "name")["rows"], [dict(name="Verified")])
        self.assertEqual(self.feed.requests, [INDEX])

    def test_offline_export_history_cannot_fetch_missing_or_damaged_files(self):
        self.full_exports()
        self.feed.mod_release.set()
        self.feed.responses[MANIFEST + "ExportUpgrades_en.json!r1"] = (200, dict(ExportUpgrades=[
            dict(uniqueName="/official", name="Original")]))
        self.refresh("upgrades")
        self.assertEqual(self.page("mods", "--fields", "id")["rows"], [dict(id="/official")])
        self.stop()
        path = self.root / "warframe/exports/ExportUpgrades"
        path.write_bytes(path.read_bytes().replace(b"Original", b"Tampered"))
        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("mods", "--fields", "id")["rows"], [dict(id="/mod")])
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"codex"}'))
        self.assertEqual(self.feed.requests, [INDEX])

    def test_failed_codex_read_cannot_mix_revisions_after_restart(self):
        self.exports()
        original = self.page("codex")
        self.exports(changed="Weapons")
        index = lzma.decompress(self.feed.responses[INDEX][1])
        broken = index.replace(b"ExportDrones_en.json!00_ab+cd+a", b"ExportDrones_en.json!bad")
        self.feed.responses[INDEX] = (200, lzma.compress(broken, format=lzma.FORMAT_ALONE))
        self.feed.responses[MANIFEST + "ExportDrones_en.json!bad"] = (200, dict(ExportDrones=[{}]))
        self.restart()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"codex"}'))

        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("codex")["rows"], original["rows"])
        self.assertEqual(self.feed.requests, [INDEX])

    def test_normal_codex_files_reopen_only_for_their_export_origin(self):
        self.exports()
        original = self.page("codex")
        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("codex")["rows"], original["rows"])
        self.assertEqual(self.feed.requests, [INDEX])

        self.stop()
        self.feed.responses["/other" + INDEX] = (503, b"down")
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}/other",
                        NO_PROXY="127.0.0.1"):
            self.start()
        self.feed.requests.clear()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"codex"}'))
        self.assertEqual(self.feed.requests, ["/other" + INDEX])

    def test_saved_official_upgrades_without_community(self):
        self.full_exports()
        self.feed.responses["/latest"] = (503, b"unavailable")
        self.refresh("upgrades")
        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("mods", "--fields", "id")["rows"], [dict(id="/mod")])
        self.assertFalse(any(url.startswith(MANIFEST) for url in self.feed.requests))

    def maintain(self, *names):
        return subprocess.run([n.client, "--json", "--socket", self.path, "warframe", "refresh", *names],
                              capture_output=True, timeout=12)

    def test_full_refresh_populates_consumers_and_reopens_without_network(self):
        self.full_exports()
        self.feed.items["Enemy.json"] = [dict(uniqueName="/enemy", name="Unit", type="Corpus")]
        self.feed.items["Arcanes.json"] = [dict(uniqueName="/arcane", name="Stone")]
        self.feed.mod_release.set()
        self.feed.responses.update({
            "/languages.json": (200, {"/label": dict(value="Translated")}),
            "/solNodes.json": (200, {"SolNode1": dict(value="Node", type="Spy")}),
            "/ExportRegions.json": (200, {"A": dict(masteryExp=30), "AToBJunction": {}})})
        result = self.maintain("all", "recipes", "community", "nodes")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        receipt = json.loads(result.stdout)
        self.assertTrue(receipt["success"])
        self.assertEqual([row["source"] for row in receipt["results"]],
                         ["nodes", "languages", "exports", "wfcd", "star-chart"])
        self.assertEqual(self.feed.requests.count(INDEX), 1)
        self.assertEqual(sum(url.startswith(MANIFEST) for url in self.feed.requests), 16)
        for name in self.feed.items:
            self.assertEqual(self.feed.requests.count(ROOT + name), 1, name)
        self.assertNotIn("/worldState.php", self.feed.requests)
        self.feed.requests.clear()
        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.assertEqual(self.page("codex")["total"], len(PARTS) + 1)
        self.assertEqual(self.page("items", "file:Recipes|SortieRewards")["total"], 4)
        self.assertEqual(self.page("mods", "--fields", "name")["rows"], [dict(name="Example Mod")])
        self.assertEqual(self.page("recipes")["total"], 3)
        self.assertEqual(self.page("enemies", "--fields", "name")["rows"], [dict(name="Unit")])
        self.assertEqual(self.feed.requests, [INDEX])
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_EXPORTS}"))

    def test_scoped_refresh_validates_plan_first_and_reports_partial_failure(self):
        self.full_exports()
        self.assertNotEqual(self.maintain("weapons", "invalid").returncode, 0)
        self.assertEqual(self.feed.requests, [])
        self.refresh("weapons")
        self.assertCountEqual(self.feed.requests, [INDEX, MANIFEST + "ExportWeapons_en.json!00_ab+cd+a"])
        self.feed.responses[MANIFEST + "ExportUpgrades_en.json!r1"] = (200, dict(ExportUpgrades=[{}]))
        result = self.maintain("upgrades", "resources", "resources", "manifest")
        self.assertEqual(result.returncode, 1)
        output = json.loads(result.stdout)
        self.assertFalse(output["success"])
        self.assertEqual([(r["source"], r["success"]) for r in output["results"]],
                         [("upgrades", False), ("resources", True), ("manifest", True)])
        self.assertTrue(output["results"][0]["error"])
        self.assertFalse((self.root / "warframe/exports/ExportUpgrades").exists())
        self.assertNotIn(MANIFEST + "ExportRecipes_en.json!v1", self.feed.requests)

    def test_missing_files_do_not_produce_a_full_refresh_receipt(self):
        self.exports()
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_EXPORTS}"))
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_WFCD}"))


    def test_invalid_release_does_not_displace_last_usable_catalog(self):
        self.full_exports()
        self.refresh("exports")
        original = self.page("codex")["rows"]
        old = self.feed.responses[INDEX][1]
        broken = lzma.decompress(old).replace(b"ExportWeapons_en.json!00_ab+cd+a",
                                              b"ExportWeapons_en.json!unavailable")
        self.feed.responses[INDEX] = (200, lzma.compress(broken, format=lzma.FORMAT_ALONE))
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_EXPORTS}"))
        self.assertEqual(self.page("codex")["rows"], original)
        self.feed.responses[INDEX] = (503, b"down")
        self.restart()
        self.assertEqual(self.page("codex")["rows"], original)


    def test_unverified_community_partition_cannot_replace_resident_or_saved_release(self):
        self.feed.items["Enemy.json"] = [dict(uniqueName="/a", name="Original", type="Corpus")]
        self.feed.items["Arcanes.json"] = [dict(uniqueName="/arcane", name="Stone")]
        self.feed.mod_release.set()
        self.refresh("wfcd")
        original = self.page("enemies")["rows"]
        self.feed.items["Enemy.json"][0]["name"] = "Not published"
        self.feed.items["Mods.json"][0]["name"] = "Changed"
        self.feed.corrupt = ROOT + "Mods.json"
        self.assertIn("PROVIDER", self.query("refresh_knowledge {source:KNOWLEDGE_WFCD}"))
        self.assertEqual(self.page("enemies")["rows"], original)
        self.restart()
        self.feed.requests.clear()
        self.assertEqual(self.page("enemies")["rows"], original)
        self.assertEqual(self.feed.requests, [])


    def test_manifest_and_file_refreshes_do_not_share_a_receipt(self):
        self.feed.items["Enemy.json"] = [dict(uniqueName="/a", name="First", type="Corpus")]
        self.feed.items["Arcanes.json"] = [dict(uniqueName="/arcane", name="Stone")]
        first = self.connect()
        second = self.connect()
        full = n.encode("refresh_knowledge {source:KNOWLEDGE_WFCD}")
        self.feed.corrupt = ROOT + "Mods.json"
        first.sendall(full)
        self.assertTrue(self.feed.mod_requested.wait(4))
        second.sendall(n.encode("refresh_knowledge {source:KNOWLEDGE_COMMUNITY}"))
        self.feed.mod_release.set()
        self.assertIn("PROVIDER", n.receive(first))
        self.assertIn("KNOWLEDGE_COMMUNITY", n.receive(second))
        self.assertEqual(self.feed.requests.count("/latest"), 2)

    def local_catalogs(self):
        exports, knowledge = self.root / "official", self.root / "community"
        exports.mkdir()
        knowledge.mkdir()
        for part in (*PARTS, "Recipes", "SortieRewards"):
            key = "Export" + part
            row = dict(uniqueName="/" + part, name="Local " + part, totalDamage=45)
            if part == "SortieRewards":
                row = dict(rewardName="/Prize", name="Local Prize")
            entries = [row]
            if part == "Weapons":
                entries.append(dict(uniqueName="/Hidden", name="Local Hidden", excludeFromCodex=True))
            (exports / f"{key}_en.json").write_text(json.dumps({key: entries}))
        mod = dict(uniqueName="/Mod", name="Offline Mod", polarity="Madurai", type="Rifle",
                   baseDrain=0, fusionLimit=5, compatName="Rifle")
        (exports / "ExportUpgrades_en.json").write_text(json.dumps(dict(ExportUpgrades=[mod])))
        enemy = dict(uniqueName="/Bot", name="Unit", faction="Test", shield=0,
                     drops=[dict(location="Offline Mod", chance=0.2, rarity="Rare", type="Mods")])
        (knowledge / "WFCDEnemy.json").write_text(json.dumps(dict(version="archive", entries=[enemy])))
        return exports, knowledge

    def test_local_reference_sources_are_per_dataset_and_never_displace_managed_data(self):
        exports, knowledge = self.local_catalogs()
        choices = ("--exports-dir", str(exports), "--knowledge-dir", str(knowledge))
        group = self.page("mods,codex,items,enemies,drops", *choices)["results"]
        self.assertEqual([r["total"] for r in group], [1, len(PARTS), 9, 1, 1])
        self.assertEqual(group[0]["rows"][0]["base_drain"], 0)
        self.assertEqual(group[0]["rows"][0]["compat"], "Rifle")
        for table in group[1:3]:
            names = [r["name"] for r in table["rows"]]
            self.assertEqual(names, sorted(names, key=str.lower))
        self.assertEqual(group[3]["rows"][0]["shield"], 0)
        self.assertEqual(group[3]["revision"], group[4]["revision"])
        self.assertEqual(group[4]["rows"][0]["item"], "Offline Mod")
        for expr in ("name:Offline", "compat:Rif", "text:ffline"):
            self.assertEqual(self.page("mods", expr, "--exports-dir", str(exports), "--fields", "name")["rows"],
                             [{"name": "Offline Mod"}], expr)
        for expr in ("name=Offline", "compat=Rif", "type:Rif"):
            self.assertEqual(self.page("mods", expr, "--exports-dir", str(exports))["rows"], [], expr)
        self.assertFalse(self.feed.requests)
        self.exports()
        managed = self.page("codex")
        self.assertNotEqual(group[1]["revision"], managed["revision"])
        self.assertNotIn("Local Weapons", [r["name"] for r in managed["rows"]])
        self.feed.requests.clear()
        custom = self.page("codex", "excluded=true", "--exports-dir", str(exports), "--include-excluded")
        self.assertEqual([r["name"] for r in custom["rows"]], ["Local Hidden"])
        again = self.page("codex")
        self.assertEqual(again["revision"], managed["revision"])
        self.assertEqual(again["rows"], managed["rows"])
        self.assertFalse(self.feed.requests)

    def test_mod_pages_use_folded_names_and_stable_source_ties(self):
        exports, _ = self.local_catalogs()
        rows = [dict(uniqueName=key, name=name) for key, name in
                [("/a", "Zulu"), ("/b", "Zebra"), ("/d", "apple"), ("/c", "APPLE"), ("/z", "Alpha")]]
        rows[2].update(fusionLimit=2, polarity="AP_ATTACK", rarity="Uncommon")
        rows[3]["fusionLimit"] = 1
        (exports / "ExportUpgrades_en.json").write_text(json.dumps(dict(ExportUpgrades=rows)))
        args = ("--exports-dir", str(exports))
        first = self.page("mods", *args, "--limit", "1", "--fields", "name")
        self.assertEqual(first["rows"], [{"name": "Alpha"}])
        self.assertEqual(first["total"], 5)
        page = self.page("mods", *args, "--offset", "1", "--limit", "2", "--fields", "id")
        self.assertEqual(page["rows"], [{"id": "/d"}, {"id": "/c"}])
        for text in ("AP_ATTACK", "Uncommon"):
            self.assertEqual(self.page("mods", "text:" + text, *args, "--fields", "id")["rows"], [dict(id="/d")])
        self.assertEqual(self.page("mods", *args, "--order", "fusionLimit", "--limit", "2", "--fields", "id")["rows"],
                         [dict(id="/c"), dict(id="/d")])
        ordered = self.page("mods", *args, "--order", "name", "--fields", "name")
        self.assertEqual([r["name"] for r in ordered["rows"]], ["Alpha", "apple", "APPLE", "Zebra", "Zulu"])
        reverse = self.page("mods", *args, "--order=-name", "--fields", "id")
        self.assertEqual([r["id"] for r in reverse["rows"]], ["/a", "/b", "/d", "/c", "/z"])
        self.assertEqual(self.page("mods", *args, "--order", "id", "--limit", "1")["rows"][0]["id"], "/a")
        for expr in ("name>Alpha", "name<=Zulu", "base_drain~2", "masteryReq>=5"):
            self.assertIn("INVALID", self.query('local_dataset {directory:%s query {dataset:"mods" filter:%s}}'
                                                % (json.dumps(str(exports)), json.dumps(expr))), expr)

    def test_local_items_preserve_partition_rows_while_codex_resolves_identity(self):
        exports, _ = self.local_catalogs()
        source = exports / "ExportWarframes_en.json"
        source.write_text(source.read_text().replace("/Warframes", "/Weapons"))
        tables = self.page("codex,items", "id=/Weapons", "--exports-dir", str(exports),
                           "--fields", "name")["results"]
        self.assertEqual(tables[0]["rows"], [{"name": "Local Weapons"}])
        self.assertEqual(tables[1]["rows"], [{"name": "Local Warframes"}, {"name": "Local Weapons"}])
        self.assertFalse(self.feed.requests)

    def test_selected_export_files_and_local_failures_are_isolated(self):
        exports, knowledge = self.local_catalogs()
        (exports / "ExportRecipes_en.json").unlink()
        args = ("--exports-dir", str(exports))
        selected = self.page("items", *args, "--export-file", "ExportWeapons_en.json",
                             "--export-file", "ExportWarframes_en.json", "--order", "name", "--fields", "name")
        self.assertEqual([r["name"] for r in selected["rows"]], ["Local Hidden", "Local Warframes", "Local Weapons"])
        group = self.page("items,enemies", *args, "--knowledge-dir", str(knowledge))["results"]
        self.assertIn("error", group[0])
        self.assertEqual(group[1]["total"], 1)
        link = knowledge / "WFCDEnemy.json"
        file = knowledge / "moved"
        link.rename(file)
        link.symlink_to(file)
        for call in (["items", *args, "--export-file", "../ExportWeapons_en.json"],
                     ["items", *args, "--export-file", "NotAnExport.json"],
                     ["items", "--export-file", "NotAnExport.json"],
                     ["items", "--export-file", "../ExportWeapons_en.json"],
                     ["mods", "--export-file", "ExportWeapons_en.json"],
                     ["items", "--include-excluded"],
                     ["enemies", "--knowledge-dir", str(knowledge)],
                     ["mods", "--knowledge-dir", str(knowledge)]):
            result = subprocess.run([n.client, "--socket", self.path, "warframe", "query", *call],
                                    capture_output=True, timeout=5)
            self.assertNotEqual(result.returncode, 0, call)
        self.assertFalse(self.feed.requests)

    def test_local_catalog_continuation_rechecks_source_content(self):
        exports, _ = self.local_catalogs()
        root = json.dumps(str(exports))
        op = f'local_dataset {{directory:{root} query {{dataset:"codex" limit:1'
        initial = self.query(op + "}}")
        epoch, revision = re.search(r"epoch: (\d+)\s+revision: (\d+)", initial).groups()
        more = op + f" offset:1 expected {{epoch:{epoch} revision:{revision}}}" + "}}"
        self.assertIn("dataset_page", self.query(more))
        file = exports / "ExportWeapons_en.json"
        file.write_text(file.read_text().replace("Local", "Other"))
        self.assertIn("CONFLICT", self.query(more))
        self.assertFalse(self.feed.requests)

    def test_export_properties_filter_sort_and_project_only_named_columns(self):
        exports, _ = self.local_catalogs()
        args = ("--exports-dir", str(exports))
        (exports / "ExportWeapons_en.json").write_text(json.dumps(dict(ExportWeapons=[
            dict(uniqueName="/A", name="A", totalDamage=200, criticalChance=0.2, trigger="Auto", masteryReq=5),
            dict(uniqueName="/B", name="B", totalDamage=45, criticalChance=0, masteryReq=4),
            dict(uniqueName="/C", name="C")])))
        self.assertNotIn("total_damage", self.page("items", *args)["rows"][0])
        for dataset in ("items", "codex"):
            page = self.page(dataset, "masteryReq>=5 file:Weap totalDamage>100", *args, "--fields", "name,mastery")
            self.assertEqual(page["rows"], [dict(name="A", mastery=5)])
        rows = self.page("items", "category=Weapons AND total_damage>=45", *args, "--order", "-total_damage",
                         "--fields", "name,total_damage,critical_chance,trigger")["rows"]
        self.assertEqual(rows, [dict(name="A", total_damage=200, critical_chance=0.2, trigger="Auto"),
                                dict(name="B", total_damage=45, critical_chance=0, trigger=None)])
        self.assertEqual(self.page("codex", "category=Weapons critical_chance=null", *args,
                                   "--fields", "name")["rows"], [dict(name="C")])
        (exports / "ExportWarframes_en.json").write_text(json.dumps(dict(ExportWarframes=[
            dict(uniqueName="/W", name="Warframe", health=50, abilities=[dict(name="Arc"), dict(name="Bolt")])])))
        rows = self.page("items", "health>0 AND abilities~Bolt", *args,
                         "--fields", "name,abilities,abilities_count")["rows"]
        self.assertEqual(rows, [dict(name="Warframe", abilities="Arc, Bolt", abilities_count=2)])
        (exports / "ExportRecipes_en.json").write_text(json.dumps(dict(ExportRecipes=[
            dict(uniqueName="/BP", resultType="/Gun", buildTime=600, buildPrice=30,
                 ingredients=[dict(ItemType="/Metal")], secretIngredients=[], num=2)])))
        rows = self.page("items", "build_time>300", *args,
                         "--fields", "result_type,build_price,ingredients_count,secret_ingredients_count,result_count")["rows"]
        self.assertEqual(rows, [dict(result_type="/Gun", build_price=30, ingredients_count=1,
                                     secret_ingredients_count=0, result_count=2)])
        self.assertFalse(self.feed.requests)

    def test_mod_stats_and_enemy_version_are_queryable_without_a_managed_refresh(self):
        exports, knowledge = self.local_catalogs()
        mod = dict(uniqueName="/Mod", name="Local", polarity="AP_ATTACK", description=["Modifies", "damage."],
                   levelStats=[dict(stats=["+10% Damage"]), dict(stats=["+20% Damage", "Rank Two"])])
        (exports / "ExportUpgrades_en.json").write_text(json.dumps(dict(ExportUpgrades=[mod])))
        rows = self.page("mods", "polarity=v AND effects~10", "--exports-dir", str(exports),
                         "--fields", "name,description,max_stats")["rows"]
        self.assertEqual(rows, [dict(name="Local", description="Modifies damage.", max_stats="+20% Damage\nRank Two")])
        for expr, total in (("polarity~v", 1), ("polarity~p", 0), ("polarity~d|ATT", 1), ("polarity!=v", 0)):
            self.assertEqual(self.page("mods", expr, "--exports-dir", str(exports))["total"], total, expr)
        for dataset in ("enemies", "drops"):
            rows = self.page(dataset, "--knowledge-dir", str(knowledge), "--fields", "source_version")["rows"]
            self.assertEqual(rows, [dict(source_version="archive")])
        self.assertFalse(self.feed.requests)


    def test_stale_diagnostics_continuation_cannot_commit_a_new_observation(self):
        import sqlite3
        from contextlib import closing
        from foundry import attach

        owner = self.connect()
        attach(owner)

        def publish(seq):
            self.assertIn("published: true", self.query(f'''observe_stock {{
                sequence:{seq} baseline:{seq} profile {{name:"Pilot"}}
                equipment {{item:"/unknown-{seq}" owned:1}}
            }}''', owner))

        publish(1)
        first = self.page("diagnostics")
        stale = ('read_dataset {dataset:"diagnostics" limit:1 offset:1 expected {epoch:%d revision:%d}}'
                 % (first["epoch"], first["revision"]))
        with closing(sqlite3.connect(self.db)) as db:
            def audit():
                return db.execute("SELECT observation FROM resolution_audit").fetchone()[0]

            previous = audit()
            publish(2)
            self.assertIn("CONFLICT", self.query(stale))
            self.assertEqual(audit(), previous)
            self.assertNotEqual(self.page("diagnostics")["epoch"], first["epoch"])
            self.assertNotEqual(audit(), previous)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
