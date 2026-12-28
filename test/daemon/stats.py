"""Independent wire checks for target-specific calculations, not live combat measurements."""
import json
import lzma
import re
import subprocess
import unittest
from pathlib import Path

from feed import LocalFeed
from foundry import attach
import notifications as n

VASTO = "/Lotus/Weapons/Tenno/Pistols/PrimeVasto/PrimeVastoPistol"
MESA = "/Lotus/Powersuits/Cowgirl/MesaPrime"
NOURISH = "/Lotus/Powersuits/Devourer/Abilities/DevourerConsumeAbility"
PISTOL = "/Lotus/Upgrades/Mods/Pistol/"
INDEX = "/PublicExport/index_en.txt.lzma"
WEAPONS = "/PublicExport/Manifest/ExportWeapons_en.json!w"
FRAMES = "/PublicExport/Manifest/ExportWarframes_en.json!f"


def pistol(path, rank, position):
    return f'upgrades {{ item:"{PISTOL}{path}" rank:{rank} slot:{position} }}'


def inline(kind, definition, upgrades=(), **fields):
    return {"build": {"class": kind, "definition_id": definition, "config": {"upgrade_slots": upgrades}, **fields}}


def synergy(outburst=True):
    melee = "/Lotus/Upgrades/Mods/Melee/"
    arcane = "/Lotus/Upgrades/CosmeticEnhancers/Offensive/"
    topaz = ("/Lotus/Upgrades/Invigorations/ArchonCrystalUpgrades/"
             "ArchonCrystalUpgradeWeaponCritBoostFromHeatMythic")
    weapon = [
        dict(topology_slot="mod-1", item_type=PISTOL + "Expert/WeaponCritChanceModBeginnerExpert", rank=10),
        dict(topology_slot="mod-2", item_type=PISTOL + "Expert/PrimedWeaponCritDamageMod", rank=10),
    ]
    if outburst:
        weapon.append(dict(topology_slot="arcane-1", item_type=arcane + "MultishotForCombo", rank=5))
    dagger = [
        dict(topology_slot="mod-1", item_type=melee + "DualStat/CorruptedHeavyDamageChargeSpeedMod", rank=3),
        dict(topology_slot="mod-2", item_type=melee + "WeaponMeleeStealthLethalMod", rank=3),
        dict(topology_slot="arcane-1", item_type=arcane + "PermaComboOnFinisher", rank=3),
    ]
    shards = [dict(slot_id=f"shard-{i}", upgrade=dict(UpgradeType=topaz)) for i in range(1, 6)]
    return {"weapon": inline("secondary", VASTO, weapon, skill_tree="0102"),
            "melee": inline("melee", "/Lotus/Weapons/Tenno/Melee/Dagger/CeramicDagger", dagger, skill_tree="0010"),
            "warframe": inline("warframe", MESA, shard_slots=shards)}


def keyed(rows, field="key"):
    return {row[field]: row for row in rows}


def metric_values(item):
    return {row["name"]: row["value"] for row in item["metrics"]}


def states(reply):
    result = []
    for value in reply.split("states {")[1:]:
        metrics = {}
        # Nested source metrics can have the same names as the state totals.
        for block in re.findall(r"metrics \{([^}]+)\}", value.partition("sources {")[0]):
            key = re.search(r'name: "([^"]+)"', block)[1]
            amount = re.search(r"value: (\S+)", block)
            metrics[key] = float(amount[1]) if amount else 0.0
        result.append(metrics)
    return result


class Stats(LocalFeed, n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.weapon = dict(uniqueName=VASTO, productCategory="Pistols", trigger="SEMI",
                           damagePerShot=[16.5, 16.5, 77] + [0] * 17, totalDamage=110, multishot=1,
                           criticalChance=0.22, criticalMultiplier=2.4000001, procChance=0.22000003,
                           fireRate=2.5000002, magazineSize=6, reloadTime=1)
        frame = dict(uniqueName=MESA, health=100, shield=75, power=100, armor=125, sprintSpeed=1.1)
        names = b"ExportWeapons_en.json!w\r\nExportWarframes_en.json!f\r\n"
        self.feed.responses.update({
            INDEX: (200, lzma.compress(names, format=lzma.FORMAT_ALONE)),
            WEAPONS: (200, dict(ExportWeapons=[self.weapon])),
            FRAMES: (200, dict(ExportWarframes=[frame])),
        })

    def weapon_stats(self, mods="", extra=""):
        return self.query(f'read_stats {{ selections {{ role:SECONDARY loadout {{ definition:"{VASTO}" '
                          + mods + " } } " + extra + " }")

    def test_direct_fire_and_frame_share_manifest_not_catalog_payloads(self):
        reply = self.weapon_stats()
        self.assertIn("not live verified", reply)
        self.assertEqual(2, reply.count("outcomes {"))
        self.assertAlmostEqual(143.88, states(reply)[0]["expected_target_damage_per_trigger"], places=3)
        request = dict(selections=[dict(role="SECONDARY", loadout=dict(definition=VASTO))])
        out = subprocess.check_output([n.client, "--socket", self.path, "--json", "warframe", "build-stats", "-"],
                                      input=json.dumps(request).encode(), timeout=4)
        first = json.loads(out)["states"][0]
        self.assertEqual(first["mode"], "selected")
        self.assertEqual({item["name"]: item["value"] for item in first["metrics"]}, states(reply)[0])
        self.assertNotIn(FRAMES, self.feed.requests)
        reduced = states(self.weapon_stats(extra="armor:2700"))[0]
        self.assertAlmostEqual(0.9, reduced["armor_reduction"], places=5)
        self.assertLess(reduced["expected_target_damage_per_trigger"], 143.88)
        frame = f'read_stats {{ selections {{ role:FRAME loadout {{ definition:"{MESA}" '
        self.assertIn("rank unknown", self.query(frame + "} } }"))
        result = states(self.query(frame + "rank:30 } } }"))[0]
        self.assertEqual((250, 175, 150), (result["health"], result["shield"], result["energy"]))
        for key in (INDEX, WEAPONS, FRAMES):
            self.assertEqual(self.feed.requests.count(key), 1)

    def test_topology_precedes_element_pairing_and_conditional_damage(self):
        mods = [pistol("Expert/WeaponCritChanceModBeginnerExpert", 10, 7),
                pistol("Expert/PrimedWeaponCritDamageMod", 10, 6),
                pistol("WeaponFireIterationsSPMod", 10, 5),
                pistol("WeaponStatusChanceSPMod", 10, 4),
                pistol("DualStat/PoisonEventPistolMod", 3, 3),
                pistol("Expert/PrimedWeaponElectricityDamageMod", 7, 2),
                pistol("Expert/WeaponFireDamageModExpert", 10, 1),
                pistol("PistolStatusDamageDuoMod", 5, 0)]
        frame = f'selections {{ role:FRAME loadout {{ definition:"{MESA}" }} }}'
        request = 'bounds:true effects { key:"weapon/galvanized-diffusion" count:4 } ' + frame
        result = self.weapon_stats(" ".join(mods), request)
        self.assertIn("Galvanized per-status", result)
        self.assertEqual(result, self.weapon_stats(" ".join(reversed(mods)), request))
        selected, inactive, lower, upper = states(result)
        self.assertEqual(upper, selected)
        self.assertEqual(lower, inactive)
        self.assertAlmostEqual(inactive["multishot"], 2.1, places=4)
        self.assertGreater(selected["multishot"], inactive["multishot"])
        for key, value in {"reload_time": 1 / 1.85, "critical_chance": .6314,
                           "critical_multiplier": 2.3990232944488525 * 2.1,
                           "damage.corrosive": 198, "damage.heat": 181.5}.items():
            self.assertAlmostEqual(selected[key], value, places=3)
        self.assertIn("INVALID", self.weapon_stats(" ".join(mods), request.replace("count:4", "count:5")))
        self.assertIn("INVALID", self.weapon_stats(mods[0] + mods[0]))
        self.assertIn("INVALID", self.weapon_stats(extra='effects { key:"unknown" count:1 }'))

    def test_replacement_and_source_ids_are_validated_before_fetch(self):
        for value in ['replaced_slot:0', 'replaced_slot:4 abilities:"/ability"',
                      'replaced_slot:1 abilities:"/first" abilities:"/second"',
                      'ability_ranks { key:"/ability" value:4 }',
                      'upgrade_slots { key:1 value:"missing" }',
                      'shards:"/one" shard_slots:"first" shard_slots:"second"']:
            with self.subTest(value=value):
                request = f'read_stats {{ selections {{ role:FRAME loadout {{ definition:"{MESA}" {value} }} }} }}'
                self.assertIn("INVALID", self.query(request))
        self.assertFalse(self.feed.requests)

    def test_appended_empty_damage_channels_preserve_the_reviewed_profile(self):
        self.weapon["damagePerShot"].extend([0, 0, 0])
        result = states(self.weapon_stats())[0]
        self.assertAlmostEqual(143.88, result["expected_target_damage_per_trigger"], places=3)

    def test_damage_in_an_appended_channel_is_not_silently_discarded(self):
        self.weapon["damagePerShot"].extend([0, 0, 1])
        result = self.weapon_stats()
        self.assertNotIn("states {", result)
        self.assertIn("no longer matches", result)

    def test_truncated_damage_channels_are_not_a_complete_profile(self):
        self.weapon["damagePerShot"].pop()
        self.assertIn("no longer matches", self.weapon_stats())

    def test_missing_profile_and_changed_export_are_not_zero_damage(self):
        result = self.query('read_stats { selections { role:PRIMARY loadout { definition:"/unknown" } } }')
        self.assertIn("No reviewed profile", result)
        self.assertNotIn(INDEX, self.feed.requests)
        self.weapon["multishot"] = 3
        changed = self.weapon_stats()
        self.assertNotIn("states {", changed)
        self.assertIn("no longer matches", changed)

    def test_live_loadout_requires_exact_equipment_cursor(self):
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            game.sendall(n.encode('observe_stock { sequence:1 baseline:1 instances_observed:true '
                                  f'equipment {{ item:"{VASTO}" owned:1 }} '
                                  f'instances {{ id:"gun" item:"{VASTO}" collection:"Pistols" configs {{}} }} }}'))
            self.assertIn("published: true", n.receive(game))
            page = self.query('read_dataset { dataset:"instances" }')
            mark = re.search(r"cursor \{([^}]+)\}", page)[1]
            request = ('read_stats { selections { role:SECONDARY gear { instance:"gun" snapshot:0 expected { '
                       + mark + " } } } }")
            self.assertIn("states {", self.query(request))
            game.sendall(n.encode('observe_stock { sequence:2 baseline:2 instances_observed:true '
                                  f'equipment {{ item:"{VASTO}" }} }}'))
            self.assertIn("published: true", n.receive(game))
            self.assertIn("CONFLICT", self.query(request))

    def test_saved_member_binds_revision_and_definition(self):
        def edit(revision, body):
            result = self.query(f'edit_build {{ mutation_id:"{n.identity(revision)}" id:"g" '
                                f'revision:{revision} {body} }}')
            self.assertIn(f"revision: {revision + 1}", result)

        edit(0, f'kind:CREATE name:"Test" definition:"{VASTO}"')
        member = dict(id="m", kind="source_revision", snapshot=dict(
            definition_id=VASTO, content=dict(item_rank=30), presentation=dict(upgrades=[
                dict(source_slot=1, canonical_id=PISTOL + "WeaponClipMaxMod", rank=5)])))
        edit(1, 'kind:PUT_MEMBER member:"m" document:' + json.dumps(json.dumps(member)))
        request = 'read_stats { selections { role:SECONDARY saved { id:"m" group { id:"g" revision:2 } } } }'
        result = self.query(request)
        self.assertIn("revision: 2", result)
        self.assertEqual(states(result)[0]["magazine"], 8)
        edit(2, 'kind:RENAME name:"New"')
        self.assertIn("CONFLICT", self.query(request))

    def named(self, *args, error=None, stdin=None):
        command = [n.client, "--socket", self.path, "--json", "warframe", "build-stats", *args]
        run = subprocess.run(command, input=stdin, text=True, capture_output=True, timeout=8)
        if error:
            self.assertGreater(run.returncode, 0, run.stderr)
            if isinstance(error, str):
                self.assertIn(error, run.stderr)
            return run.stderr
        self.assertEqual(run.returncode, 0, run.stderr)
        return json.loads(run.stdout)

    def buildset(self, data, target, *args, error=None):
        return self.named("--buildset", "-", "--target", target, *args, stdin=json.dumps(data), error=error)

    def labels(self):
        self.weapon["name"] = "Vasto Prime"
        self.feed.responses[FRAMES][1]["ExportWarframes"][0]["name"] = "Mesa Prime"

    def observe(self, game, active=(1,), duplicate=False, seq=1):
        from player import payload
        parents = [{"ItemId": {"$oid": f"p{i}"}, "p": {"ItemId": {"$oid": "gun"}, "mod": index},
                    "s": {"ItemId": "frame", "mod": 0}} for i, index in enumerate(active)]
        raw = {"CurrentLoadOutIds": {"NORMAL": [row["ItemId"] for row in parents]},
               "LoadOutPresets": {"NORMAL": parents + [{"ItemId": "inactive", "p": {"ItemId": "gun", "mod": 0}}]}}
        other = f'instances {{ id:"copy" item:"{VASTO}" collection:"Pistols" configs {{}} }}' if duplicate else ""
        response = self.query(f'''observe_stock {{
            sequence:{seq} baseline:{seq} instances_observed:true
            inventory_source:"{payload(dict(raw=raw))}"
            equipment {{item:"{VASTO}" owned:{1 + duplicate}}} equipment {{item:"{MESA}" owned:1}}
            instances {{id:"gun" item:"{VASTO}" collection:"Pistols" configs {{}}
                configs {{index:1 {pistol("WeaponClipMaxMod", 5, 1)} }} }}
            instances {{id:"frame" item:"{MESA}" collection:"Suits" xp:900000 configs {{}} }}
            {other}
        }}''', game)
        self.assertIn("published: true", response)

    @staticmethod
    def metrics(reply):
        return metric_values(reply["states"][0])

    def test_active_karak_packet_and_neutral_target_boundary(self):
        from player import payload
        fixtures = Path(__file__).resolve().parents[1] / "fixtures"
        weapons = json.loads((fixtures / "ranged_stats_exports.json").read_bytes())
        karak = next(row for row in weapons if row["name"] == "Karak")
        self.feed.responses[WEAPONS][1]["ExportWeapons"] = [karak]
        raw = {"CurrentLoadOutIds": {"NORMAL": ["preset"]},
               "LoadOutPresets": {"NORMAL": [{"ItemId": "preset", "l": {"ItemId": "gun", "mod": 1}}]}}
        rifle = "/Lotus/Upgrades/Mods/Rifle/"
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            receipt = self.query(f'''observe_stock {{
                sequence:1 baseline:1 instances_observed:true
                inventory_source:"{payload(dict(raw=raw))}"
                equipment {{item:"{karak["uniqueName"]}" owned:1}}
                instances {{id:"gun" item:"{karak["uniqueName"]}" collection:"LongGuns" configs {{}}
                    configs {{index:1
                        upgrades {{slot:0 item:"{rifle}WeaponDamageAmountMod" rank:8}}
                        upgrades {{slot:7 item:"{rifle}WeaponStatusChanceSPMod" rank:8}}
                    }} }}
            }}''', game)
            self.assertIn("published: true", receipt)
            result = self.named("Karak", "--armor", "616")
        self.assertEqual(result["bindings"][0]["config"], 1)
        self.assertIn("Galvanized per-status damage is excluded", result["excluded"])
        outcomes = {r["tier"]: r for r in result["states"][0]["outcomes"]}
        self.assertEqual({k: v["health"] for k, v in outcomes.items()}, {0: 39, 1: 58})

        # The older native packet and target captures supply independent inputs,
        # not a correction to bake into neutral damage. All channels here exceed 1.
        profiles = json.loads((fixtures / "native_profile_packets.json").read_bytes())["cases"]
        profile = next(p for p in profiles if p["definition_id"] == karak["uniqueName"])
        hits = json.loads((fixtures / "native_health_hit.json").read_bytes())["cases"]
        hit = next(h for h in hits if h["packet"]["quantization"] == "quantized"
                   and h["packet"]["scalar"] == outcomes[0]["raw"])
        target = hit["target"]
        self.assertEqual(self.metrics(result)["armor_reduction"], target["armor_reduction"])
        self.assertEqual(self.metrics(result)["critical_multiplier"], profile["hit_critical_multiplier"])
        weight = sum(w * target["multipliers"].get(channel, 1) for channel, w in profile["hit_weights"].items())
        # Level 10 Tusk Heavy Gunner, chest shots on 889fb646affd: 47, 71, 47, 47, 71.
        projected = {tier: round(row["raw"] * weight * (1 - target["armor_reduction"]))
                     for tier, row in outcomes.items()}
        self.assertEqual(projected, {0: 47, 1: 71})

    def test_exact_owned_loadout_reopens_as_first_read_after_restart(self):
        import os
        from unittest.mock import patch
        self.labels()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.observe(game, (1, 1))
            result = self.named("vAsTo PrImE", "--with", "suit=Mesa Prime", "--config-for", "suit=0")
            self.assertEqual([(i["slot"], i["instance"], i["config"]) for i in result["bindings"]],
                             [("item", "gun", 1), ("suit", "frame", 0)])
            self.assertEqual(self.metrics(result)["magazine"], 8)
            self.assertAlmostEqual(self.metrics(result)["reload_time"], .8)
            self.assertEqual(self.metrics(self.named(VASTO, "--config", "0"))["magazine"], 6)
            self.named("Vasto", error="not found")
        self.assertIn("dataset_page", self.query('read_dataset {dataset:"instances"}'))
        self.stop()
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}",
                        NO_PROXY="127.0.0.1"):
            self.start()
        saved = self.named("gun", "--with", "suit=" + MESA)
        self.assertNotEqual(saved["equipment"]["epoch"], result["equipment"]["epoch"])
        self.assertEqual(saved["bindings"], result["bindings"])
        self.assertEqual(saved["states"], result["states"])
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.named("gun", error="no observed equipment")

    def test_equipment_and_active_config_ambiguity_are_separate(self):
        self.labels()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.observe(game, (1, 0), duplicate=True)
            for key in (VASTO, "Vasto Prime"):
                self.assertIn("copy, gun", self.named(key, "--config", "1", error="ambiguous equipment"))
            self.named("gun", error="explicit config required")
            self.named("copy", error="explicit config required")
            self.named("copy", "--config", "1", error="config 1 not found")
            self.named("gun", "--config", "0", "--with", "other=gun", "--config-for", "other=1",
                       error="duplicate equipment instance")
            self.assertEqual(self.metrics(self.named("gun", "--config", "1"))["magazine"], 8)

    def test_catalog_targets_need_no_owned_gear(self):
        self.labels()
        base = self.named("Vasto Prime", "--unmodded", "--bounds")
        self.assertAlmostEqual(self.metrics(base)["expected_target_damage_per_trigger"], 143.88, places=3)
        self.assertTrue(base["bindings"][0]["unmodded"])
        self.assertNotIn("equipment", base)
        self.assertEqual([row["mode"] for row in base["states"]], ["selected", "inactive", "lower", "upper"])
        self.assertLess(self.metrics(self.named(VASTO, "--unmodded", "--armor", "2700"))[
            "expected_target_damage_per_trigger"], 15)
        self.assertEqual(self.metrics(self.named("Mesa Prime", "--unmodded"))["health"], 250)
        self.named("Vasto Prime", "--unmodded", "--config", "0", error="cannot select")

    def test_authored_slots_topology_and_effect_keys(self):
        self.labels()
        mods = [dict(topology_slot=str(i), item_type=PISTOL + path, rank=rank) for i, (path, rank) in enumerate([
            ("DualStat/PoisonEventPistolMod", 3), ("Expert/PrimedWeaponElectricityDamageMod", 7),
            ("Expert/WeaponFireDamageModExpert", 10), ("WeaponFireIterationsSPMod", 10)])]
        build = {"class": "secondary", "definition_id": VASTO, "config": {"upgrade_slots": mods[::-1]},
                 "topology": {"regions": [{"slots": [{"id": str(i)} for i in range(4)]}]}}
        data = {"suit": {"item": "Mesa Prime", "unmodded": True}, "sidearm": {"build": build}}
        path = self.root / "saved-buildset.json"
        path.write_text(json.dumps(data))
        flags = ("--target", "sidearm", "--effect", "sidearm/galvanized-diffusion=4", "--bounds")
        result = self.named("--buildset", path, *flags)
        self.assertEqual(result["bindings"][0]["definition"], VASTO)
        self.assertAlmostEqual(self.metrics(result)["damage.corrosive"], 198, places=3)
        self.assertAlmostEqual(self.metrics(result)["damage.heat"], 181.5, places=3)
        self.assertEqual(result["conditions"][0]["key"], "sidearm/galvanized-diffusion")
        self.assertEqual(result["states"][0]["metrics"], result["states"][3]["metrics"])
        build["config"]["upgrade_slots"] = mods
        self.assertEqual(self.named("--buildset", "-", *flags, stdin=json.dumps(data)), result)
        self.named("--buildset", path, error="missing buildset target")
        self.named("--buildset", path, *flags, "--with", "suit=frame", error="new slot")
        self.named("--buildset", path, *flags, "--effect", "sidearm/galvanized-diffusion=3", error="unique effect")
        mods[0]["topology_slot"] = "1"
        self.named("--buildset", "-", *flags, stdin=json.dumps(data), error="inline topology")

    def test_explicit_nourish_ranks_without_frame_xp(self):
        data = {"weapon": inline("secondary", VASTO), "frame": inline("warframe", MESA)}
        frame = data["frame"]["build"]
        frame["config"]["ability_override"] = dict(Ability=NOURISH, Index=0)
        for rank, (viral, seconds) in enumerate([(26.4, 10), (33, 15), (39.6, 20), (49.5, 25)]):
            with self.subTest(rank=rank):
                frame["ability_ranks"] = {NOURISH: rank}
                result = self.metrics(self.buildset(data, "weapon", "--effect", "frame/nourish=1"))
                self.assertAlmostEqual(result["damage.viral"], viral, places=3)
                self.assertEqual(result["nourish.seconds"], seconds)
        frame["ability_ranks"] = {NOURISH: 4}
        self.buildset(data, "weapon", error=True)

    def test_nova_override_suppresses_only_the_replaced_slot(self):
        fixture = Path(__file__).resolve().parents[1] / "fixtures/frame_stats_exports.json"
        self.feed.responses[FRAMES][1]["ExportWarframes"] = json.loads(fixture.read_text())
        data = {"frame": inline("warframe", "/Lotus/Powersuits/AntiMatter/Anti", rank=30)}
        config = data["frame"]["build"]["config"]
        config["ability_override"] = dict(Ability=NOURISH, Index=0)
        self.assertIn("molecular_prime.slow", self.metrics(self.buildset(data, "frame")))
        native = "/Lotus/Powersuits/AntiMatter/Abilities/MolecularPrimeAbility"
        config["ability_ranks"] = {native: 0, NOURISH: 1}
        explicit = self.metrics(self.buildset(data, "frame"))
        self.assertEqual(explicit["molecular_prime.wave_seconds"], 2)
        self.assertEqual(explicit["molecular_prime.blast_damage"], 150)
        self.assertEqual(explicit["nourish.seconds"], 15)
        del config["ability_ranks"]
        config["ability_override"]["Index"] = 3
        result = self.metrics(self.buildset(data, "frame"))
        self.assertAlmostEqual(result["nourish.viral"], .45, places=3)
        self.assertFalse(any(key.startswith("molecular_prime.") for key in result))

    def test_combo_bounds_trace_outburst_and_each_topaz_shard(self):
        result = self.buildset(synergy(), "weapon", "--bounds")
        bounds = keyed(result["states"], "mode")
        lower = keyed(bounds["lower"]["sources"])
        upper = keyed(bounds["upper"]["sources"])
        combo = metric_values(lower["melee/combo"])
        self.assertEqual((combo["initial_combo"], combo["combo"], combo["multiplier"]), (66, 66, 4))
        self.assertEqual(metric_values(upper["melee/combo"])["multiplier"], 12)
        self.assertIn("melee/evolution-3", lower["melee/combo"]["depends_on"])
        self.assertEqual(lower["weapon/arcane-1"]["depends_on"], ["melee/combo"])
        for i in range(1, 6):
            with self.subTest(shard=i):
                shard = metric_values(upper[f"warframe/shard-{i}"])
                self.assertAlmostEqual(shard["critical_chance"], .75, places=5)
        for mode, outburst, topaz in [("lower", .8, 0), ("upper", 2.4, 3.75)]:
            with self.subTest(mode=mode):
                totals = metric_values(bounds[mode])
                self.assertAlmostEqual(totals["critical_chance"], .22 * (1 + 1.87 + outburst + topaz), places=4)
                self.assertAlmostEqual(totals["critical_multiplier"], 2.3990232944488525 * (1 + 1.1 + outburst),
                                       places=3)

    def test_outburst_uses_recovered_combo_unless_explicitly_consumed(self):
        for effect, initial, hits, multiplier, bonus in [
                ("melee/melee-crescendo=15", 126, 126, 7, 1.4),
                ("melee/melee-crescendo=60", 220, 220, 12, 2.4),
                ("melee/combo=0", 66, 0, 1, 0)]:
            with self.subTest(effect=effect):
                result = self.buildset(synergy(), "weapon", "--effect", "weapon/secondary-outburst=1",
                                       "--effect", effect)
                combo = metric_values(keyed(result["states"][0]["sources"])["melee/combo"])
                self.assertEqual((combo["initial_combo"], combo["combo"], combo["multiplier"]),
                                 (initial, hits, multiplier))
                self.assertAlmostEqual(self.metrics(result)["critical_chance"], .22 * (1 + 1.87 + bonus), places=4)

    def test_reviewed_combo_is_available_without_outburst(self):
        result = self.buildset(synergy(outburst=False), "weapon")
        combo = keyed(result["conditions"])["melee/combo"]
        self.assertIs(combo["enabled"], True)
        self.assertIs(combo["automatic"], False)
        self.assertEqual(combo["limit"], 220)

    def test_lone_gun_is_automatic_and_depends_on_primary_presence(self):
        data = {"sidearm": inline("secondary", VASTO, skill_tree="0000")}
        alone = self.buildset(data, "sidearm", "--bounds")
        self.assertEqual(self.metrics(alone)["magazine"], 26)
        condition = keyed(alone["conditions"])["sidearm/lone-gun"]
        self.assertIs(condition["automatic"], True)
        self.assertIs(condition["enabled"], True)
        self.assertEqual(condition["selected"], 1)
        bounds = keyed(alone["states"], "mode")
        self.assertEqual(metric_values(bounds["inactive"])["magazine"], 26)
        self.assertEqual(metric_values(bounds["inactive"]), metric_values(bounds["upper"]))
        for count in (0, 1):
            with self.subTest(count=count):
                self.buildset(data, "sidearm", "--bounds", "--effect", f"sidearm/lone-gun={count}", error=True)

        data["primary"] = inline("primary", "/Test/Rifle")
        paired = self.buildset(data, "sidearm", "--bounds")
        self.assertEqual(self.metrics(paired)["magazine"], 12)
        condition = keyed(paired["conditions"])["sidearm/lone-gun"]
        self.assertIs(condition["automatic"], True)
        self.assertIs(condition["enabled"], False)
        self.assertEqual(condition["selected"], 0)
        added = set(paired["excluded"]) - set(alone["excluded"])
        self.assertRegex(" ".join(added), r"(?i)context|primary|rifle")

    def test_delayed_name_resolution_rejects_inventory_replacement(self):
        from unittest.mock import patch
        from feed import Feed
        original = Feed.do_GET

        def delayed(feed):
            if feed.path == WEAPONS:
                self.feed.quoted.set()
                self.feed.release.wait(5)
            return original(feed)

        self.labels()
        with self.connect() as game, self.connect() as client, patch.object(Feed, "do_GET", delayed):
            self.assertIn("game_lease", attach(game))
            self.observe(game)
            client.sendall(n.encode('read_stats {selections {item {selector:"Vasto Prime"}}}'))
            try:
                self.assertTrue(self.feed.quoted.wait(3))
                self.observe(game, (0,), seq=2)
            finally:
                self.feed.release.set()
            self.assertIn("CONFLICT", n.receive(client))


if __name__ == "__main__":
    unittest.main(argv=[__file__])
