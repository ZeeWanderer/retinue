"""Progress from one observed Arsenal, independently of local favorites and prices."""
import os
import re
import unittest
from unittest.mock import patch

from feed import LocalFeed
from foundry import attach
from player import payload
import notifications as n


class Progress(LocalFeed, n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))
        self.feed.responses["/ExportRegions.json"] = (200, {
            "A": {"masteryExp": 80}, "B": {"masteryExp": 40},
            "HomeToMarsJunction": {}, "IgnoredJunction": {}, "Unscored": {"masteryExp": 0}})
        self.sequence = 0

    def publish(self, raw, level=1):
        self.sequence += 1
        packed = payload({"raw": raw})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:{self.sequence} baseline:{self.sequence} profile {{level:{level}}}
            equipment {{item:"/item" xp:900000}} equipment {{item:"/gone" xp:50000}}
            inventory_source:"{packed}"
        }}''', self.game))
        return self.read()

    def read(self):
        page = self.query("watch_arsenal {}")
        self.assertIn("equipment_observed: true", page)
        cursor = re.search(r"cursor \{([^}]+)\}", page)[1]
        return f"read_mastery {{ arsenal {{{cursor}}} }}"

    def test_counts_once_per_mode_and_reuses_only_verified_metadata_offline(self):
        missions = [dict(Tag="A", Completes=6), dict(Tag="A", Completes=2, Tier=1),
                    dict(Tag="B", Completes=1), dict(Tag="HomeToMarsJunction", Completes=2),
                    dict(Tag="HomeToMarsJunction", Completes=1), dict(Tag="Unscored", Completes=7),
                    dict(Tag="IgnoredJunction", Completes=2)]
        skills = dict(LPS_PILOTING=3, LPS_DRIFT_RIDING=1, LPP_SPACE=500)
        op = self.publish(dict(XPInfo=[], Missions=missions, PlayerSkills=skills))
        self.assertNotIn("/ExportRegions.json", self.feed.requests)
        result = self.query(op)
        # 6000 for a suit + 1000 unlisted + 200 nodes + 2000 junctions + 6000 Intrinsics.
        for field in ("normal: 2", "steel: 1", "junctions: 1", "steel_junctions: 1",
                      "nodes_total: 2", "junctions_total: 1", "railjack: 3", "duviri: 1",
                      "current: 12700", "required: 7500"):
            self.assertIn(field, result)
        version = re.search(r"version: (\d+)", result)[1]
        self.assertEqual(self.query(op), result)
        self.assertEqual(self.feed.requests.count("/ExportRegions.json"), 1)
        self.game.close()
        self.stop()
        cache = self.root / "warframe/mastery-regions.json"
        saved = cache.read_bytes()
        os.utime(cache, (1, 1))
        self.feed.responses["/ExportRegions.json"] = (200, {"A": {"masteryExp": -3}})
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}"):
            self.start()
        offline = self.query(self.read())
        self.assertEqual(self.feed.requests.count("/ExportRegions.json"), 2)
        self.assertIn("current: 12700", offline)
        self.assertIn("version: " + version, offline)
        self.assertEqual(saved, cache.read_bytes())
        self.assertIn("CONFLICT", self.query(op))

    def test_absent_observations_are_not_zero_and_do_not_invent_progress(self):
        op = self.publish(dict(PlayerSkills=dict(LPS_PILOTING=11, LPS_DRIFT_RIDING=1)))
        result = self.query(op)
        self.assertIn("duviri: 1", result)
        for field in ("railjack:", "chart {", "rank {"):
            self.assertNotIn(field, result)
        op2 = self.publish(dict(Missions=[], PlayerSkills={}, XPInfo=[]), level=6)
        result = self.query(op2)
        self.assertIn("CONFLICT", self.query(op))
        self.assertIn("railjack: 0", result)
        self.assertIn("duviri: 0", result)
        self.assertIn("nodes_total: 2", result)
        self.assertNotIn("rank {", result)

    def test_legendary_rank_threshold_is_linear_after_thirty(self):
        # Synthetic node weights give exactly 2,397,500 XP including equipment.
        self.feed.responses["/ExportRegions.json"] = (200, {
            "A": {"masteryExp": 800000}, "B": {"masteryExp": 790500}, "AToBJunction": {}})
        raw = dict(XPInfo=[], Missions=[dict(Tag="A", Completes=1, Tier=1), dict(Tag="B", Completes=1)],
                   PlayerSkills={})
        for level, required, current in ((28, 142500, 437500), (30, 147500, 147500), (31, 147500, 0)):
            result = self.query(self.publish(raw, level))
            self.assertIn(f"required: {required}", result)
            if current:
                self.assertIn(f"current: {current}", result)
            else:
                self.assertNotIn("current:", result)

    def test_missing_chart_keeps_observations_without_totals_or_xp(self):
        self.feed.responses["/ExportRegions.json"] = (503, b"unavailable")
        op = self.publish(dict(XPInfo=[], Missions=[dict(Tag="A", Completes=1)], PlayerSkills={}))
        summary = self.query(op)
        self.assertIn("normal: 1", summary)
        self.assertIn("railjack: 0", summary)
        self.assertNotIn("nodes_total:", summary)
        self.assertNotIn("rank {", summary)
        self.assertFalse((self.root / "warframe/mastery-regions.json").exists())


    def test_explicit_chart_refresh_updates_summary_and_rejects_stale_success(self):
        op = self.publish(dict(Missions=[dict(Tag="A", Completes=1)]))
        self.assertIn("nodes_total: 2", self.query(op))
        self.feed.responses["/ExportRegions.json"] = (200, {"A": dict(masteryExp=80), "AToBJunction": {}})
        request = "refresh_knowledge {source:KNOWLEDGE_STAR_CHART}"
        self.assertIn("knowledge_receipt", self.query(request))
        self.assertIn("nodes_total: 1", self.query(op))
        self.feed.responses["/ExportRegions.json"] = (200, {})
        self.assertIn("PROVIDER", self.query(request))
        self.assertIn("nodes_total: 1", self.query(op))


    def test_repeat_weapon_recipe_shares_equipment_with_foundry_without_duplicating_instances(self):
        self.feed.items["Warframes.json"][0]["components"] = [
            dict(uniqueName="/blade", itemCount=1), dict(uniqueName="/blade", itemCount=1),
            dict(uniqueName="/alloy", itemCount=8)]
        self.feed.responses["/PublicExport/Manifest/ExportRecipes_en.json!v1"] = (200, dict(ExportRecipes=[
            dict(uniqueName="/item_bp", resultType="/item", ingredients=[
                dict(ItemType="/blade", ItemCount=1), dict(ItemType="/blade", ItemCount=1),
                dict(ItemType="/alloy", ItemCount=8)])]))

        for seq, copies in enumerate((2, 1, 0), 1):
            instances = "".join(f'instances {{ id:"x{i}" item:"/blade" collection:"Melee" }}'
                                for i in range(copies))
            self.assertIn("published: true", self.query(f'''observe_stock {{
                sequence:{seq} baseline:{seq} profile {{level:8}} instances_observed:true
                counts {{item:"/alloy" owned:8}}
                equipment {{item:"/blade" owned:{copies}}} {instances}
            }}''', self.game))
            page = self.query("watch_arsenal {}")
            self.assertEqual(page.count("allocated: 1\n"), copies, page)
            self.assertIn("allocated: 8", page)
            self.assertEqual("complete_sets: 1" in page, copies == 2, page)
            self.assertNotIn("complete_sets: 2", page)
            foundry = self.query("watch_foundry {}")
            self.assertIn(f"covered: {int(copies == 2)}", foundry)
            self.assertEqual(sorted(map(int, re.findall(r"owned: (\d+)", foundry))),
                             sorted(filter(bool, [8, copies])))


if __name__ == "__main__":
    unittest.main(argv=[__file__])
