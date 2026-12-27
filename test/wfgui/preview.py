"""Exercise the desktop's actual daemon subscriptions and mounted artwork."""
import os
import subprocess
import sys
import unittest
from unittest.mock import patch

gui = sys.argv.pop()
import notifications as n
from account import LOGIN, market_provider
from feed import LocalFeed, PIXEL, RELIC_FILE, ROOT
from foundry import attach
from planner import PlanFixture


class Preview:
    def preview(self, page):
        self.feed.responses.update({
            "/worldState.php": (200, dict(ActiveMissions=[], Conquests=[
                dict(Type=kind, Activation=1700000000000, Expiry=2180000000000)
                for kind in ("CT_LAB", "CT_HEX")])),
            "/solNodes.json": (200, {"SolNode1": {"value": "Pago"}}),
        })
        output = self.root / f"{page}.png"
        for scale in (100, 120):
            result = subprocess.run([gui, "--live", "--page", page, "--preview", output, "--size", "1600x950",
                                     "--scale", str(scale)], timeout=10, capture_output=True, text=True,
                                    env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertRegex(result.stdout, r"Mounted artwork: [1-9]\d* bytes")
            self.assertTrue(output.read_bytes().startswith(b"\x89PNG"))
        self.assertIn("/worldState.php", self.feed.requests)
        return result


class MarketFixture(Preview, LocalFeed, n.Harness):
    def setUp(self):
        self.provider = market_provider(self)
        with patch.dict(os.environ, RETINUE_TEST_MARKET_PORT=str(self.provider.server_port)):
            super().setUp()


class Orders(MarketFixture, unittest.TestCase):
    def test_personal_orders_use_exact_ids_and_do_not_touch_the_public_order_book(self):
        self.provider.orders.append(dict(id="o2", itemId="i2", type="buy", platinum=4,
                                         quantity=6, rank=0, perTrade=3, visible=False))
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug=slug, id=item, i18n=dict(en=dict(name="Same label", thumb=f"items/images/en/{slug}.png")))
            for item, slug in [("i1", "part"), ("i2", "mod"), ("i3", "other")]]))
        for slug in ("part", "mod", "other"):
            self.feed.responses[f"/1/items/images/en/{slug}.png"] = (200, PIXEL)
        with self.connect() as peer:
            self.assertIn("desktop_lease", self.query("attach_desktop {}", peer))
            self.assertIn('account: "a"', self.query("market {" + LOGIN + "}", peer))
        self.preview("market")
        self.assertIn("/1/items/images/en/part.png", self.feed.requests)
        self.assertIn("/1/items/images/en/mod.png", self.feed.requests)
        self.assertNotIn("/1/items/images/en/other.png", self.feed.requests)
        for mode, key in (("edit", "o2"), ("remove", "o2"), ("edit", "Same label")):
            output = self.root / f"order-{mode}-{key}.png"
            result = subprocess.run(
                [gui, "--live", "--page", f"market:{mode}", "--select", key,
                 "--preview", output, "--target", "market.editor"],
                timeout=8, capture_output=True, text=True,
                env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
            self.assertEqual(result.returncode == 0, key == "o2", result.stderr)
            self.assertEqual(output.exists(), key == "o2")
        self.assertFalse(any(path.startswith("/v2/orders/") for path in self.feed.requests))
        self.assertFalse(self.provider.issued)


class Desktop(Preview, LocalFeed, n.Harness, unittest.TestCase):
    def test_foundry_cold_launch_before_first_inventory(self):
        self.feed.items["Misc.json"].append(dict(uniqueName="/cell", name="Orokin Cell",
                                                 category="Misc", imageName="cell.png"))
        self.feed.items["Warframes.json"][0]["components"].append(dict(uniqueName="/cell", itemCount=1))
        for name in ("item", "part", "cell"):
            self.feed.responses[f"/2/{name}.png"] = (200, PIXEL)
        self.preview("foundry")
        self.preview("foundry:part")
        for name in ("item", "part", "cell"):
            self.assertEqual(self.feed.requests.count(f"/2/{name}.png"), 1)
        self.assertNotIn(RELIC_FILE, self.feed.requests)
        self.assertNotIn(ROOT + "Mods.json", self.feed.requests)
        self.assertNotIn("/v2/items", self.feed.requests)

    def test_inventory_and_mastery_read_the_public_catalog_but_no_orders_until_presented(self):
        game = self.connect()
        self.assertIn("game_lease", attach(game))
        self.assertIn("published: true", self.query(
            'observe_stock { sequence:1 baseline:1 counts {item:"/blade_bp" owned:1} '
            'equipment {item:"/item" owned:1 xp:100} }', game))
        self.feed.responses["/2/item.png"] = (200, PIXEL)
        self.feed.responses["/2/part.png"] = (200, PIXEL)
        self.feed.responses["/1/items/images/en/part.png"] = (200, PIXEL)
        self.preview("inventory")
        self.assertIn("/v2/items", self.feed.requests)
        self.preview("inventory:sets")
        self.assertIn("/1/items/images/en/part.png", self.feed.requests)
        self.preview("mastery")
        self.assertIn("/2/item.png", self.feed.requests)
        self.assertIn("/2/part.png", self.feed.requests)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        self.assertNotIn(RELIC_FILE, self.feed.requests)

    def test_ranked_inventory_artwork_does_not_depend_on_market_availability(self):
        self.feed.mod_release.set()
        self.feed.items["Mods.json"][0]["imageName"] = "serration.png"
        self.feed.items["Arcanes.json"] = [dict(uniqueName="/arc", name="Arcane", imageName="energize.png")]
        self.feed.responses["/v2/items"] = (503, {})
        for name in ("serration", "energize"):
            self.feed.responses[f"/2/{name}.png"] = (200, PIXEL)
        game = self.connect()
        self.assertIn("game_lease", attach(game))
        self.assertIn("published: true", self.query(
            'observe_stock {sequence:1 baseline:1 equipment {item:"/item" owned:1} upgrades_observed:true '
            'upgrades {item:"/mod" rank:3 owned:1} upgrades {item:"/arc" rank:0 owned:2}}', game))
        self.preview("inventory:mods")
        self.assertIn("/2/serration.png", self.feed.requests)
        self.assertNotIn(ROOT + "Arcanes.json", self.feed.requests)
        self.preview("inventory:arcanes")
        self.assertIn("/2/energize.png", self.feed.requests)

    def test_browsing_equipment_needs_no_group_copy_or_external_search(self):
        self.feed.responses["/2/item.png"] = (200, PIXEL)
        for tab in ("equipment", "discover"):
            self.preview("builds:" + tab)
        self.assertIn("/2/item.png", self.feed.requests)
        for item in ("/item", "unknown"):
            result = subprocess.run(
                [gui, "--live", "--page", "builds:equipment", "--select", item,
                 "--preview", self.root / "detail.png"], timeout=8, capture_output=True,
                text=True, env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
            self.assertEqual(result.returncode == 0, item == "/item", result.stderr)
        self.assertFalse(any("/api/v1/builds" in url for url in self.feed.requests))

    def test_discover_equipment_reaches_list_before_previewing_a_build(self):
        self.overframe("/item")
        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[]))
        self.feed.responses["/2/item.png"] = (200, PIXEL)
        listing = "/api/v1/builds/?item_id=87&limit=30&offset=0&sort_by=Score"
        self.feed.responses[listing] = (200, dict(count=52, results=[
            dict(id=30+i, item_data=dict(id=87), title=f"Build {i+1}", formas=i, score=50-i,
                 author=dict(username="Author"), updated="2026-07-01T00:00:00Z") for i in range(30)]))
        for scale, key in ((100, "/item"), (120, "First Prime")):
            output = self.root / f"browse-{scale}.png"
            result = subprocess.run([gui, "--live", "--page", "builds:discover", "--select", key,
                                     "--preview", output, "--size", "1600x950", "--scale", str(scale)],
                                    timeout=10, capture_output=True, text=True,
                                    env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(output.read_bytes().startswith(b"\x89PNG"))
        self.assertIn(listing, self.feed.requests)
        self.assertFalse(any("/db/mods." in path for path in self.feed.requests))

    def test_foundry_filters_open_on_the_mounted_toolbar(self):
        self.feed.responses["/2/item.png"] = (200, PIXEL)
        self.feed.responses["/2/part.png"] = (200, PIXEL)
        self.preview("foundry:filters")

    def test_truncated_thumbnail_does_not_abort_the_other_decodes(self):
        self.feed.responses["/2/item.png"] = (200, PIXEL[:24])
        self.feed.responses["/2/part.png"] = (200, PIXEL)
        result = self.preview("foundry")
        self.assertEqual(result.stderr.count("thumbnail skipped"), 1)

    def test_relic_card_includes_both_portrait_and_rewards(self):
        self.feed.release.set()
        first = self.feed.items["Relics.json"][0]
        first["imageName"] = "relic.png"
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="blade", gameRef="/blade", i18n=dict(en=dict(
                name="Blade", thumb="items/images/en/part.png", subIcon="sub_icons/blade.png")))]))
        self.feed.responses["/2/relic.png"] = (200, PIXEL)
        self.feed.responses["/1/sub_icons/blade.png"] = (200, PIXEL)
        self.preview("relics")
        self.assertIn(RELIC_FILE, self.feed.requests)
        self.assertEqual(self.feed.requests.count("/2/relic.png"), 1)
        self.assertEqual(self.feed.requests.count("/1/sub_icons/blade.png"), 1)
        self.assertNotIn("/1/items/images/en/part.png", self.feed.requests)


class PlanWindows(PlanFixture, unittest.TestCase):
    def test_reopen_after_restart_reads_the_exact_plan_and_never_solves_on_a_miss(self):
        import contextlib
        import sqlite3

        self.feed.mod_release.set()
        self.feed.responses["/2/item.png"] = (200, PIXEL)
        self.feed.responses["/worldState.php"] = (200, dict(ActiveMissions=[]))
        self.create()
        stamp = self.stamp(self.solve())

        def show(number):
            output = self.root / f"group-{number}.png"
            result = subprocess.run([gui, "--live", "--page", "builds", "--select", "g",
                                     "--preview", output, "--size", "1600x950", "--scale", "120"],
                                    timeout=8, capture_output=True, text=True,
                                    env=dict(os.environ, RETINUE_SERVICE_SOCKET=self.path))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(output.read_bytes().startswith(b"\x89PNG"))
            return self.query("read_builds {}")

        self.check_group(show(1), 1, stamp)
        self.restart()
        self.check_group(show(2), 1, stamp)
        # Only an exact read validates the payload. A directory read or metadata
        # recheck alone cannot see this damage, and a new solve would mint a stamp.
        self.stop()
        with contextlib.closing(sqlite3.connect(self.db)) as db, db:
            db.execute("UPDATE build_plan SET result=X'01' WHERE id='g'")
        self.restart()
        self.check_group(self.query("read_builds {}"), 1, stamp)
        self.check_group(show(3), 1, 0)


class Visibility(MarketFixture, unittest.TestCase):
    def test_previous_visibility_does_not_change_online_status(self):
        previous = self.root / "games/warframe/market-presence.json"
        previous.parent.mkdir(parents=True, exist_ok=True)
        previous.write_text('{"mode":"online"}')
        previous.chmod(0o600)
        with self.connect() as peer:
            self.assertIn("desktop_lease", self.query("attach_desktop {}", peer))
            self.assertIn('account: "a"', self.query("market {" + LOGIN + "}", peer))
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="part", id="i1", i18n=dict(en=dict(name="Part", thumb="items/images/en/part.png")))]))
        self.feed.responses["/1/items/images/en/part.png"] = (200, PIXEL)
        self.preview("market")
        self.assertEqual(self.provider.connections, 0)
        self.assertFalse(self.provider.issued)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
