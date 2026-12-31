"""Selection through a real producer lease, service and optional release preview."""
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import time
import unittest

preview = None
if __name__ == "__main__":
    # Leave only the daemon, CLI and protoc paths for the shared harness.
    cases = sys.argv[4:]
    del sys.argv[4:]
    if cases[:1] == ["--preview"]:
        preview = cases[1]
        cases = ["SelectionPreview"]

import notifications as n
from foundry import attach, observe


from feed import LocalFeed, METADATA, RELIC_FILE, ROOT


class MarketFixture(LocalFeed, n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.game = self.connect()
        self.assertIn("game_lease", attach(self.game))

    def market_trace(self, start):
        events = [f"{(stamp - start) * 1000:.0f}ms {kind} {phase}"
                  for stamp, kind, phase in self.feed.events.copy() if stamp >= start]
        try:
            with self.connect() as probe:
                probe.settimeout(0.5)
                status = super().query("read_service {}", probe)
            fields = re.findall(r"\b(?:http_active|http_queued): \d+", status)
            market = re.search(r"\bmarket \{([^}]*)\}", status)
            if market:
                fields += re.findall(r"\b(?:waiting|items|prices|loading|pricing|catalog_failed|cache_write_failed): (?:\d+|true)", market[1])
            state = ", ".join(fields) or "no active counters"
        except (OSError, AssertionError, subprocess.SubprocessError) as error:
            state = f"probe failed ({type(error).__name__})"
        return f"HTTP: {', '.join(events[-12:]) or 'no events'}; service after probe: {state}"

    def query(self, operation, peer=None):
        if peer is None:
            return super().query(operation)
        start = time.monotonic()
        try:
            return super().query(operation, peer)
        except TimeoutError as error:
            error.add_note(f"{operation.split()[0]}: {self.market_trace(start)}")
            raise

    def request(self, era="lith", prices=False):
        peer = self.connect()
        peer.sendall(n.encode(f'read_relics {{ era:"{era}" fetch_prices:{int(prices)} }}'))
        return peer

    def appraisal(self):
        page = self.query("watch_arsenal {}")
        cursor = re.search(r"cursor \{([^}]+)\}", page)[1]
        def read(scope, focus=""):
            return self.query(f'read_appraisals {{ arsenal {{{cursor}}} scope:{scope} focus:"{focus}" }}')
        return read


class PublicInventory(MarketFixture):
    def test_books_share_base_price_but_never_mix_variants_or_failures(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[dict(
            slug="mod", id="item42", maxRank=10, subtypes=["regular", "atragraph"], bulkTradable=True,
            i18n=dict(en=dict(name="Test Mod", thumb="images/mod.png")))]))
        url = "/v2/orders/item/mod/top"
        zero = url + "?rank=0&subtype=regular"
        self.feed.responses[zero] = (200, dict(data=dict(sell=[
            dict(platinum=15, quantity=2, rank=0, subtype="regular",
                 user=dict(ingameName="Seller", status="ingame"))],
            buy=[dict(platinum=6), dict(platinum=8)])))
        self.feed.responses[url] = (200, dict(data=dict(
            sell=[dict(platinum=9), dict(platinum=3)], buy=[])))
        self.feed.responses[url + "?rank=10"] = (200, dict(data=dict(sell=[], buy="broken")))
        rank = 'read_quote { slug:"mod" book { rank:0 subtype:"regular" } }'
        page = self.query(rank)
        for value in ('item_id: "item42"', 'user: "Seller"', 'rank: 0', "quantity: 2",
                      'name: "Test Mod"', 'image: "images/mod.png"', "bulk_tradable: true",
                      'subtypes: "atragraph"', 'rank: 10', 'platinum: 15'):
            self.assertIn(value, page)
        self.assertLess(page.index('platinum: 8'), page.index('platinum: 6'))
        self.assertEqual(self.query(rank).split("book {")[1], page.split("book {")[1])
        self.assertEqual(self.feed.requests.count(zero), 1)
        compact = self.query('read_quote { slug:"mod" }')
        self.assertIn("platinum: 3", compact)
        self.assertNotIn("book {", compact)
        book = self.query('read_quote { slug:"mod" book {} }')
        self.assertLess(book.index("platinum: 3"), book.index("platinum: 9"))
        self.assertEqual(self.feed.requests.count(url), 1)
        for invalid in ("rank:11", "charges:0", 'subtype:"not_here"', 'subtype:"x&rank=2"'):
            self.assertIn("INVALID", self.query('read_quote { slug:"mod" book { ' + invalid + ' } }'))
        self.assertIn("PROVIDER", self.query('read_quote { slug:"mod" book { rank:10 } }'))
        evidence = self.query("read_service {}")
        for field in ("items: 1", "prices: 2", "books: 2", "failed_books: 1", "observed_ms:"):
            self.assertIn(field, evidence)
        for private in ("Seller", "item42", "/v2/", "regular", "mod.png"):
            self.assertNotIn(private, evidence)
        self.assertIn("platinum: 3", self.query('read_quote { slug:"mod" }'))
        self.assertEqual(self.feed.requests, ["/v2/items", zero, url, url + "?rank=10"])
        failures = self.query("read_incidents {game:WARFRAME}")
        self.assertIn("service.market.orders", failures)
        self.assertNotIn("Seller", failures)
        self.assertNotIn("service.market.catalog", failures)

    def test_exact_catalog_metadata_does_not_require_prices_or_stock(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug=slug, id=identifier, maxRank=10, maxCharges=3, maxCyanStars=2, maxAmberStars=1,
                 subtypes=["regular", "other"], bulkTradable=True, i18n=dict(en=dict(name="Same Name")))
            for identifier, slug in [("one", "mod"), ("ONE", "similar"), ("two", "first"), ("two", "second")]]))
        for invalid in ("", 'item_ids:"one" item_ids:"one"', 'item_ids:"not/a/provider/id"'):
            self.assertIn("INVALID", self.query("read_market_items {" + invalid + "}"))
        result = self.query('read_market_items { item_ids:"one" item_ids:"two" item_ids:"unknown" }')
        self.assertEqual(result.count("entries {"), 1)
        for field in ('slug: "mod"', 'item_id: "one"', "rank: 10", "charges: 3", "cyan_stars: 2",
                      "amber_stars: 1", 'subtypes: "other"', "bulk_tradable: true"):
            self.assertIn(field, result)
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))

    def test_personal_order_quantities_require_exact_paths_and_complete_rank_evidence(self):
        def listing(slug, path, **kwargs):
            return dict(slug=slug, id=slug, gameRef=path, i18n=dict(en=dict(name="Same")), **kwargs)
        self.feed.responses["/v2/items"] = (200, dict(data=[
            listing("ranked", "/mod", tags=["mod"], maxRank=2),
            listing("unknown", "/arc", tags=["arcane"], maxRank=2),
            listing("blade_blueprint", "/blade"),
            listing("first", "/ambiguous"), listing("second", "/ambiguous")]))
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 equipment {item:"/item"} upgrades_observed:true
            upgrades {item:"/mod" rank:0 owned:4} upgrades {item:"/mod" rank:2 owned:1}
            upgrades {item:"/arc" owned:3} upgrades {item:"/arc" rank:1 owned:2}
            counts {item:"/blade" owned:5} counts {item:"/ambiguous" owned:2}
        }''', self.game))
        result = self.query('''read_market_items {
            item_ids:"ranked" item_ids:"unknown" item_ids:"blade_blueprint" item_ids:"first"
        }''')
        for label in ("MODS", "ARCANES", "PARTS"):
            self.assertIn("category: " + label, result)
        self.assertEqual(re.findall(r"by_rank: (\d+)", result), ["4", "0", "1"])
        self.assertEqual(re.findall(r"owned: (\d+)", result), ["5"])
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))

    def test_concurrent_book_refresh_keeps_the_previous_snapshot_and_joins_one_fetch(self):
        url = "/v2/orders/item/blade/top"
        read = 'read_quote { slug:"blade" book {} }'
        refresh = 'read_quote { slug:"blade" book {} refresh:true }'
        self.feed.responses[url] = (200, dict(data=dict(sell=[dict(platinum=9)])))
        self.assertIn("platinum: 9", self.query(read))
        self.assertIn("INVALID", self.query('read_quote {slug:"blade" refresh:true}'))
        self.assertIn("INVALID", self.query('read_quote {slug:"blade" book {} prefetch:true refresh:true}'))
        del self.feed.responses[url]
        peers = [self.connect(), self.connect()]
        started = time.monotonic()
        for peer in peers:
            peer.sendall(n.encode(refresh))
        try:
            self.assertTrue(self.feed.quoted.wait(3))
            trace = self.market_trace(started)
            self.assertIn("orders received", trace)
            self.assertNotIn("orders sent", trace)
            self.assertIn("pricing: true", trace)
            self.assertNotIn("blade", trace)
            evidence = self.query("read_service {}")
            self.assertIn("http_active: 1", evidence)
            self.assertIn("waiting: 2", evidence)
            self.assertIn("pricing: true", evidence)
            self.assertIn("platinum: 9", self.query(read))
        finally:
            self.feed.release.set()
        for peer in peers:
            self.assertIn("platinum: 18", n.receive(peer))
        self.assertEqual(self.feed.requests.count(url), 2)
        self.feed.responses[url] = (200, dict(data=dict(sell="invalid")))
        self.assertIn("PROVIDER", self.query(refresh))
        self.assertIn("platinum: 18", self.query(read))
        self.assertEqual(self.feed.requests.count(url), 3)

    def test_last_complete_player_is_shared_offline_but_never_becomes_a_game_observation(self):
        player = 'read_dataset { dataset:"player" filter:"type:player_profile" fields:"name" fields:"live" fields:"platinum" }'
        lease = self.connect()
        self.assertIn("desktop_lease", self.query("attach_desktop {}", lease))
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 profile {name:"Pilot" level:7 platinum:0}
            equipment {item:"/item" owned:1 xp:900000}
            instances_observed:true instances {id:"private-loadout" item:"/item" collection:"Suits"}
            upgrades_observed:true upgrades {item:"/mod" rank:0 owned:4}
        }''', self.game))
        self.assertIn("flag: true", self.query(player))
        self.assertIn("published: true", observe(self.game, 2, [("/blade", 3)], baseline=1))
        live = self.query("watch_arsenal {}")
        self.assertNotIn("offline_at_ms", live)
        self.assertIn("stock_receipt", self.query('''observe_stock {
            sequence:3 baseline:3 more:true profile {name:"Partial"} equipment {item:"/wrong"}
        }''', self.game))
        surface = self.connect()
        mark = re.search(r"cursor \{([^}]+)\}", live)[1]
        surface.sendall(n.encode(f"watch_arsenal {{ applied {{{mark}}} }}"))
        self.game.close()
        saved = n.receive(surface)
        for value in ('name: "Pilot"', 'rank: 30', 'owned: 3', 'offline_at_ms:', 'upgrades {'):
            self.assertIn(value, saved)
        self.assertNotIn("Partial", saved)
        self.assertIn("BUSY", self.query("read_kiosk {}"))
        self.assertIn("BUSY", self.query('read_relics { era:"lith" }'))
        cache = self.root / "warframe" / "inventory.pb"
        self.assertEqual(cache.stat().st_mode & 0o777, 0o600)
        self.assertIn(b"private-loadout", cache.read_bytes())
        self.assertNotIn(b"Partial", cache.read_bytes())
        self.stop()
        self.start()
        # A cold CLI read works without starting the GUI or a game.
        offline = self.query(player)
        self.assertIn('text: "Pilot"', offline)
        self.assertIn('flag: false', offline)
        self.assertIn('count: 0', offline)
        self.assertIn('count: 3', self.query('read_dataset { dataset:"inventory" }'))
        self.assertIn('count: 900000', self.query('read_dataset { dataset:"equipment" }'))
        self.assertIn('text: "private-loadout"', self.query('read_dataset { dataset:"instances" }'))
        other = self.connect()
        self.assertIn("game_lease", attach(other))
        self.assertIn("BUSY", self.query(player))
        self.assertIn("BUSY", self.query('read_dataset { dataset:"inventory" }'))
        self.assertIn("published: true", observe(other, 1, [("/other", 2)]))
        self.assertIn("BUSY", self.query(player))
        self.assertNotIn("/blade", self.query('read_dataset { dataset:"inventory" }'))
        self.stop()
        cache.write_bytes(b"invalid")
        self.start()
        self.assertIn("STORAGE", self.query(player))
        self.assertIn("STORAGE", self.query('read_dataset { dataset:"inventory" }'))

    def test_arsenal_and_query_share_complete_stock_and_catalog(self):
        self.game.sendall(n.encode(
            'observe_stock { sequence:1 baseline:1 more:true '
            'profile { name:"Pilot" level:7 platinum:0 pending:"/item_bp" } '
            'equipment { item:"/item" owned:1 xp:900000 shards:true } }'))
        self.assertIn("stock_receipt", n.receive(self.game))
        query = self.connect()
        surface = self.connect()
        surface.sendall(n.encode("watch_arsenal {}"))
        initial = n.receive(surface)
        self.assertIn("First Prime", initial)
        self.assertNotIn("Pilot", initial)
        self.assertNotIn("observed: true", initial)
        epoch = int(initial.split("epoch: ")[1].splitlines()[0])
        revision = int(initial.split("revision: ")[1].splitlines()[0])
        surface.sendall(n.encode(f"watch_arsenal {{ applied {{ epoch:{epoch} revision:{revision} }} }}"))
        parts = [("/blade", 2), ("/blade_bp", 1)]
        self.assertIn("CONFLICT", observe(self.game, 1, parts, part=1))
        self.assertIn("published: true", observe(self.game, 1, parts, part=1, baseline=1))
        query.sendall(n.encode('read_dataset { dataset:"mastery" filter:"mastered:true shards:true" }'))
        current = n.receive(surface)
        for value in ("Pilot", "rank: 30", "shards: true", "pending: true", "owned: 2", "blueprints: 1",
                      "platinum: 0", "equipment_observed: true"):
            self.assertIn(value, current)
        self.assertIn("First Prime", n.receive(query))
        self.game.sendall(n.encode('observe_stock { sequence:2 baseline:1 counts { item:"/blade" owned:3 } }'))
        self.assertIn("published: true", n.receive(self.game))
        surface.sendall(n.encode("watch_arsenal {}"))
        updated = n.receive(surface)
        self.assertIn("owned: 3", updated)
        self.assertIn("Pilot", updated)
        self.assertIn("rank: 30", updated)
        self.assertEqual(self.feed.requests.count(ROOT + "Warframes.json"), 1)
        self.assertEqual(self.feed.requests.count("/PublicExport/index_en.txt.lzma"), 1)
        self.assertNotIn(RELIC_FILE, self.feed.requests)
        self.assertNotIn("/v2/items", self.feed.requests)

    def test_upgrade_cards_join_exact_ids_and_ranks_without_inventory(self):
        self.feed.items["Mods.json"] = [
            dict(uniqueName="/starter", name="Serration", levelStats=[dict(stats=["+10%"])]),
            dict(uniqueName="/full", name="Serration", compatName="Rifle", fusionLimit=1,
                 levelStats=[dict(stats=["+15%"]), dict(stats=["+30% <DT_FIRE_COLOR>Heat"])]),
            dict(uniqueName="/rare", name="Galvanized Hell", imageName="mod.jpg", rarity="Rare")]
        self.feed.items["Arcanes.json"] = [
            dict(uniqueName="/arc", name="Arcane", levelStats=[
                dict(stats=[r"On Pickup:\nMore Energy<LINE_SEPARATOR>+1 Revive", "+1 Revive"])])]
        self.feed.mod_release.set()
        self.assertIn("INVALID", self.query('read_upgrade_cards {}'))
        self.assertIn("INVALID", self.query('read_upgrade_cards {keys {item:"/full" rank:129}}'))
        page = self.query('''read_upgrade_cards {
            keys {item:"/unknown"} keys {item:"/full"} keys {item:"/full" rank:0}
            keys {item:"/full" rank:1} keys {item:"/rare" rank:4}
        }''')
        self.assertEqual(page.count("Serration"), 3)
        self.assertNotIn("/unknown", page)
        self.assertNotIn("+10%", page)
        self.assertEqual(page.count("effects:"), 2)
        for value in ("+15%", "+30% Heat", "galvanized", "mod.jpg", "Rifle"):
            self.assertIn(value, page)
        self.assertNotIn(ROOT + "Arcanes.json", self.feed.requests)
        both = self.query('''read_upgrade_cards {
            keys {item:"/full" rank:2} keys {item:"/arc" rank:0 arcane:true}
        }''')
        self.assertEqual(both.count("effects:"), 1)
        self.assertIn(r"On Pickup:\nMore Energy\n+1 Revive", both)
        self.assertEqual(both.count("Revive"), 1)

    def test_upgrade_evidence_is_atomic_and_only_requested_partitions_are_loaded(self):
        self.feed.items["Arcanes.json"] = [dict(uniqueName="/arc", name="Example Arcane", levelStats=[{}, {}, {}])]
        self.feed.mod_release.set()
        self.assertIn("stock_receipt", self.query('''observe_stock {
            sequence:1 baseline:1 more:true equipment {item:"/item" owned:1}
            instances_observed:true upgrades_observed:true
            upgrades {item:"/mod" rank:0 owned:4}
            instances {id:"weapon" item:"/item" collection:"Suits"
                configs {index:0 upgrades {slot:1 item:"/mod" rank:3}}
                configs {index:1 upgrades {slot:1 item:"/mod" rank:3}}}
        }''', self.game))
        self.assertNotIn("upgrades {", self.query("watch_arsenal {}"))
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 part:1 upgrades {item:"/mod" rank:3 owned:1}
            upgrades {item:"/mod" owned:2} upgrades {item:"/arc" rank:2 owned:1}
        }''', self.game))
        def cursor():
            return re.search(r"upgrades \{([^}]+)\}", self.query("watch_arsenal {}"))[1]
        mark = cursor()
        self.assertNotIn(ROOT + "Mods.json", self.feed.requests)
        request = f'read_upgrades {{ expected {{{mark}}} }}'
        mods = self.query(request)
        self.assertEqual(mods.count("Example Mod"), 3)
        self.assertEqual(mods.count('equipped_in: "First Prime"'), 1)
        self.assertIn('id: "/mod#?"', mods)
        self.assertIn('id: "/mod#0"', mods)
        self.assertIn("rank: 0", mods)
        self.assertNotIn(ROOT + "Arcanes.json", self.feed.requests)
        self.assertIn("published: true", observe(self.game, 2, [("/blade", 6)], baseline=1))
        self.assertEqual(cursor(), mark)
        self.assertEqual(self.query(request), mods)
        arcanes = self.query(f'read_upgrades {{ expected {{{mark}}} arcanes:true }}')
        self.assertIn("Example Arcane", arcanes)
        self.assertIn("limit: 2", arcanes)
        self.assertNotIn("Example Mod", arcanes)
        self.assertNotIn("/v2/items", self.feed.requests)
        self.assertIn("INVALID", self.query('''observe_stock {
            sequence:3 baseline:3 equipment {item:"/item"} upgrades_observed:true
            upgrades {item:"/mod" rank:0 owned:1} upgrades {item:"/mod" rank:0 owned:2}
        }''', self.game))
        self.assertEqual(cursor(), mark)
        self.assertIn("published: true", self.query(
            'observe_stock { sequence:4 baseline:4 equipment {item:"/item"} upgrades_observed:true }', self.game))
        self.assertIn("EXPIRED", self.query(request))
        known_empty = self.query(f'read_upgrades {{ expected {{{cursor()}}} }}')
        self.assertIn("upgrade_inventory {", known_empty)
        self.assertNotIn("items {", known_empty)
        self.assertIn("published: true", observe(self.game, 5, [("/blade", 3)]))
        self.assertNotIn("upgrades {", self.query("watch_arsenal {}"))

    def test_upgrade_and_refinement_appraisals_reuse_only_the_exact_public_book(self):
        root = "/Lotus/Types/Game/Projections/T1VoidProjectionG"
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="mod", gameRef="/mod", maxRank=10, subtypes=["regular","atragraph"],
                 i18n=dict(en=dict(name="Example Mod"))),
            dict(slug="lith_a1_relic", gameRef=root, subtypes=["intact","radiant"],
                 i18n=dict(en=dict(name="Lith A1 Relic", thumb="items/images/en/part.png")))]))
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 equipment {item:"/item"} upgrades_observed:true
            upgrades {item:"/mod" owned:1} upgrades {item:"/mod" rank:0 owned:2}
            upgrades {item:"/mod" rank:3 owned:1} upgrades {item:"/mod" rank:11 owned:1}
            counts {item:"''' + root + '''Platinum" owned:1}
            counts {item:"''' + root + '''Gold" owned:1}
        }''', self.game))
        url = "/v2/orders/item/mod/top"
        zero = url + "?rank=0&subtype=regular"
        three = url + "?rank=3&subtype=regular"
        radiant = "/v2/orders/item/lith_a1_relic/top?subtype=radiant"
        for path, value in [(url, 1), (zero, 2), (three, 9), (radiant, 15)]:
            self.feed.responses[path] = (200, dict(data=dict(sell=[dict(platinum=value)])))
        read = self.appraisal()
        self.assertIn("platinum: 1", self.query('read_quote {slug:"mod"}'))
        baseline = read("UPGRADES")
        self.assertEqual(baseline.count('slug: "mod"'), 2)
        self.assertNotIn("platinum:", baseline)
        self.assertIn("platinum: 2", read("UPGRADES", "/mod#0"))
        self.assertIn("platinum: 9", read("UPGRADES", "/mod#3"))
        self.assertIn("INVALID", read("UPGRADES", "/mod#?"))
        self.assertIn("INVALID", read("UPGRADES", "/mod#11"))
        self.assertIn("platinum: 2", self.query('read_quote { slug:"mod" book {rank:0 subtype:"regular"} }'))
        self.assertIn("platinum: 1", self.query('read_quote {slug:"mod"}'))
        self.assertIn("INVALID", read("STACKS", root+"Gold"))
        price = read("STACKS", root+"Platinum")
        self.assertIn('subtype: "radiant"', price)
        self.assertIn("platinum: 15", price)
        self.assertEqual([p for p in self.feed.requests if "/orders/" in p], [url, zero, three, radiant])

    def test_appraisals_price_only_sellable_paths_and_require_the_observed_cursor(self):
        self.feed.release.set()
        self.feed.items["Warframes.json"][0]["vaulted"] = True
        self.feed.responses["/v2/orders/item/set/top"] = (200, dict(data=dict(sell=[dict(platinum=57)])))
        self.feed.responses["/v2/orders/item/blade/top"] = (200, dict(data=dict(
            sell=[dict(platinum=21), dict(platinum=18)], buy=[dict(platinum=7), dict(platinum=11)])))
        self.feed.responses["/v2/orders/item/main/top"] = (200, dict(data=dict(
            sell=[], buy=[dict(platinum=2)])))
        observe(self.game, 1, [("/blade", 8), ("/blade_bp", 5), ("/item_bp", 3)])
        first = self.appraisal()
        stacks = first("STACKS")
        self.assertIn("vaulted: true", stacks)
        self.assertIn('slug: "blade"', stacks)
        self.assertNotIn('item: "/blade"', stacks)
        sets = first("SETS")
        self.assertIn("vaulted: true", sets)
        self.assertIn('sets: 2', sets)
        self.assertIn('ducats: 300', sets)
        self.assertEqual(sets.count("components {"), 2)
        blade = sets.split('item: "/blade_bp"', 1)[1].split("}", 1)[0]
        self.assertIn('slug: "blade"', blade)
        self.assertIn('required: 2', blade)
        self.assertIn('owned: 5', blade)
        self.assertNotIn('owned: 13', sets)
        self.assertNotIn('platinum:', sets)
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))
        self.assertIn("INVALID", first("STACKS", "/blade"))
        self.assertIn("platinum: 57", first("SETS", "/item"))
        priced = first("STACKS", "/blade_bp")
        self.assertIn("platinum: 18", priced)
        self.assertIn("bid: 11", priced)
        one_sided = first("STACKS", "/item_bp")
        self.assertNotIn("platinum:", one_sided)
        self.assertIn("bid: 2", one_sided)
        self.assertIn("platinum: 18", self.query('read_quote { slug:"blade" }'))
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)
        observe(self.game, 2, [("/blade_bp", 1)])
        self.assertIn("EXPIRED", first("STACKS", "/blade_bp"))
        self.assertIn("sets: 0", self.appraisal()("SETS"))
        observe(self.game, 3, [("/blade", 2)])
        self.assertNotIn("items {", self.appraisal()("SETS"))
        self.assertIn("INVALID", self.query("read_appraisals { scope:STACKS }"))
        self.assertNotIn(RELIC_FILE, self.feed.requests)

    def test_mastery_buys_only_outstanding_units_and_never_turns_an_empty_book_into_zero(self):
        self.feed.release.set()
        parts = self.feed.items["Warframes.json"][0]["components"]
        parts *= 2
        parts.append(dict(uniqueName="/item_bp", itemCount=1))
        def inventory(seq, main):
            msg = f'''observe_stock {{ sequence:{seq} baseline:{seq}
                equipment {{item:"/item" xp:15}}
                counts {{item:"/blade" owned:1}}
                counts {{item:"/blade_bp" owned:1}}
                {main} }}'''
            self.assertIn("published: true", self.query(msg, self.game))
            return self.appraisal()
        initial = inventory(1, 'counts {item:"/item_bp" owned:1}')
        self.assertIn('item: "/item"', initial("MASTERY"))
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))
        self.assertIn("platinum: 36", initial("MASTERY", "/item"))
        missing = inventory(2, "")
        estimate = missing("MASTERY", "/item")
        self.assertIn("valid_for_ms:", estimate)
        self.assertNotIn("platinum:", estimate)
        self.assertEqual(self.feed.requests.count("/v2/orders/item/main/top"), 1)
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)

    def test_appraisals_do_not_publish_superseded_quotes(self):
        observe(self.game, 1, [("/blade_bp", 1)])
        page = self.query("watch_arsenal {}")
        cursor = re.search(r"cursor \{([^}]+)\}", page)[1]
        op = f'read_appraisals {{ arsenal {{{cursor}}} scope:STACKS focus:"/blade_bp" }}'
        peer = self.connect()
        peer.sendall(n.encode(op))
        self.assertTrue(self.feed.quoted.wait(4))
        observe(self.game, 2, [("/item_bp", 1)])
        self.feed.release.set()
        self.assertIn("EXPIRED", n.receive(peer))

    def test_stack_lookup_does_not_pick_a_winner_for_ambiguous_paths(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug=i, gameRef="/blade_bp", i18n=dict(en=dict(name=i))) for i in ("a", "b")]))
        observe(self.game, 1, [("/blade_bp", 1)])
        read = self.appraisal()
        self.assertNotIn("slug:", read("STACKS"))
        self.assertIn("INVALID", read("STACKS", "/blade_bp"))
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))

    def test_recipe_backoff_allows_local_repair_without_refetch(self):
        path = self.root / "warframe" / "ExportRecipes_en.json"
        path.parent.mkdir(exist_ok=True)
        path.write_text('{"ExportRecipes":[{}]}')
        url = "/PublicExport/Manifest/ExportRecipes_en.json!v1"
        self.feed.responses[url] = (503, {})
        self.assertIn("STORAGE", self.query("watch_foundry {}"))
        self.assertIn("STORAGE", self.query("watch_foundry {}"))
        path.write_text(json.dumps(dict(ExportRecipes=[
            dict(uniqueName="/repaired", resultType="/blade", ingredients=[])])))
        self.assertIn("/repaired", self.query("watch_foundry {}"))
        self.assertEqual(self.feed.requests.count(url), 1)

    def test_arsenal_allocates_repeated_parts_and_joins_refined_relic_stacks(self):
        base = "/Lotus/Types/Game/Projections/T1VoidProjectionTest"
        self.feed.items["Warframes.json"][0]["components"] *= 2
        part = self.feed.items["Components.json"][0]
        part.update(tradable=True, drops=[
            dict(uniqueName=base+"Bronze", location="Lith A1 Relic"+grade,
                 type="Blade Blueprint", chance=chance)
            for grade, chance in [("", 10), (" (Radiant)", 50), (" (Radiant)", 25),
                                  (" (Exceptional)", 30), (" (Flawless)", 40)]])
        self.assertIn("published: true", observe(self.game, 1, [
            ("/blade", 3), (base+"Bronze", 1), (base+"Platinum", 2)]))
        page = self.query("watch_arsenal {}")
        self.assertEqual(page.count("allocated: 2"), 1)
        self.assertEqual(page.count("allocated: 1"), 1)
        self.assertNotIn("complete_sets:", page)
        self.assertEqual(page.count('recipes: "/blade_bp"'), 2)
        # Two slot markers and one missing-slot estimate: 1 - .9 * .5^2.
        self.assertEqual(page.count("relic_probability: 0.775"), 3)
        self.assertEqual(page.count("relic_drop: true"), 2)
        self.assertIn('name: "Blade Blueprint"', page)
        self.assertNotIn(RELIC_FILE, self.feed.requests)
        self.assertNotIn("/v2/items", self.feed.requests)
        self.assertIn("published: true", observe(self.game, 2, [("/blade", 9)]))
        page = self.query("watch_arsenal {}")
        self.assertEqual(page.count("allocated: 2"), 2)
        self.assertIn("complete_sets: 2", page)
        self.assertNotIn("relic_probability:", page)
        self.assertEqual(page.count("relic_drop: true"), 2)

    def test_part_and_blueprint_do_not_count_a_refinement_twice(self):
        relic = "/Lotus/Types/Game/Projections/T1VoidProjectionTestBronze"
        part = self.feed.items["Components.json"][0]
        source = dict(uniqueName=relic, location="Lith A1 Relic", chance=10)
        part["drops"] = [source]
        self.feed.items["Components.json"].append(dict(uniqueName="/blade_bp", name="Blueprint",
                                                       drops=[source], tradable=True))
        page = self.query("watch_arsenal {}")
        self.assertIn('name: "First Prime Blade"', page)
        self.assertIn("tradable: true", page)
        self.assertIn("relic_drop: true", page)
        self.assertNotIn("relic_probability:", page)
        self.assertIn("published: true", observe(self.game, 1, [(relic, 1)]))
        page = self.query("watch_arsenal {}")
        self.assertAlmostEqual(float(re.search(r"relic_probability: ([\d.]+)", page)[1]), .1)
        self.assertNotIn("/v2/items", self.feed.requests)

    def test_component_book_uses_exact_recipe_before_inventory_and_shares_slug_cache(self):
        self.feed.release.set()
        book = self.query('read_quote { component:"/blade" book {} }')
        self.assertIn('slug: "blade"', book)
        self.assertIn('component: "/blade"', book)
        self.assertIn("platinum: 18", book)
        direct = self.query('read_quote { slug:"blade" book {} }')
        self.assertNotIn("component:", direct)
        self.assertIn("platinum: 18", direct)
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)
        for invalid in ('component:"/blade"', 'component:"Blade" book {}',
                        'slug:"blade" component:"/blade" book {}', 'component:"/missing" book {}'):
            self.assertIn("INVALID", self.query("read_quote {" + invalid + "}"))

    def test_ambiguous_component_never_chooses_a_market_listing(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug=key, gameRef=path, i18n=dict(en=dict(name=key)))
            for key, path in [("a", "/blade"), ("b", "/blade_bp")]]))
        self.assertIn("INVALID", self.query('read_quote { component:"/blade" book {} }'))
        self.assertFalse(any("/orders/" in path for path in self.feed.requests))

    def test_alternate_blueprint_paths_are_distinct_stacks_for_one_component(self):
        self.feed.responses["/PublicExport/Manifest/ExportRecipes_en.json!v1"] = (200, dict(
            ExportRecipes=[dict(uniqueName=path, resultType="/blade", ingredients=[])
                           for path in ("/blade_bp", "/alternate", "/blade")]))
        observe(self.game, 1, [("/blade_bp", 3), ("/alternate", 4), ("/blade", 1)])
        data = self.query("watch_arsenal {}")
        self.assertIn("blueprints: 7", data)
        self.assertIn('name: "Blade Blueprint"', data)
        self.assertIn("owned: 1", data)


class Relics(MarketFixture):
    def test_partitioned_reads_do_not_request_orders_or_private_data(self):
        peer = self.connect()
        peer.sendall(n.encode('read_dataset { dataset:"market" filter:"set:true" }'))
        self.assertIn("total: 2", n.receive(peer))
        self.assertEqual(self.feed.requests, ["/v2/items"])
        peer.sendall(n.encode('read_dataset { dataset:"rewards" filter:"forma:false chance>=50" }'))
        page = n.receive(peer)
        self.assertIn('text: "blade"', page)
        self.assertIn("flag: false", page)
        self.assertIn("number: 50", page)
        self.assertEqual(self.feed.requests, ["/v2/items", *METADATA, RELIC_FILE])

    def test_planner_groups_by_family_while_selection_uses_the_fissure_tier(self):
        parts = [dict(item=dict(name="Riven Sliver", uniqueName="/sliver"), chance=50, rarity="Rare"),
                 dict(item=dict(name="Forma Blueprint"), chance=50)]
        self.feed.items["Relics.json"] += [
            dict(uniqueName="/T4VanguardA", name="Vanguard C1 Radiant", rewards=parts),
            dict(uniqueName="/T4VanguardB", name="Vanguard C1 Intact", rewards=parts),
            dict(uniqueName="/T4VanguardC", name="Vanguard C1 Intact", rewards=parts),
            dict(uniqueName="/T4Placeholder", name="Axi Relic", rewards=[])]
        read = 'read_relics { planner:true era:"vanguard"'
        self.assertIn("BUSY", self.query(read + " }"))
        public = self.query(read + " include_unowned:true }")
        self.assertIn("Vanguard C1 Relic", public)
        self.assertIn("Riven Sliver", public)
        self.assertNotIn("observed: true", public)
        self.assertNotIn("needs_prices: true", public)
        self.assertNotIn("Lith", public)
        self.assertNotIn("platinum:", public)
        self.assertNotIn("/data/relics.json", self.feed.requests)
        self.assertIn("INVALID", self.query('read_relics { era:"all" include_unowned:true }'))
        observe(self.game, 1, [("/T4VanguardA", 2), ("/T4VanguardB", 3), ("/T4VanguardC", 4), ("/sliver", 7)])
        owned = self.query(read + " }")
        self.assertIn("owned: 9", owned)
        self.assertIn("owned: 7", owned)
        self.assertIn("observed: true", owned)
        self.assertEqual(owned.count("grade:"), 3)
        self.assertLess(owned.index("Intact"), owned.index("Radiant"))
        self.assertNotIn("C1", self.query('read_relics { planner:true era:"axi" }'))
        self.assertIn("Vanguard C1 Radiant", n.receive(self.request("axi")))
        self.assertNotIn("C1", n.receive(self.request("lith")))

    def test_planner_separates_materials_from_equipment_and_shares_the_kiosk_join(self):
        read = 'read_relics { planner:true era:"lith" include_unowned:true }'
        self.assertNotIn("missing_for_mastery:", self.query(read))
        self.assertNotIn("/PublicExport/index_en.txt.lzma", self.feed.requests)
        def inventory(seq, facts):
            update = f'observe_stock {{ sequence:{seq} baseline:{seq} counts {{ item:"/blade_bp" owned:1 }} {facts} }}'
            self.assertIn("published: true", self.query(update, self.game))
            return self.query(read).split('name: "Lith B2')[0]
        parts = inventory(1, 'equipment { item:"/item" xp:899999 }')
        for fact in ('equipment: "/item"', 'required: 2', 'all_parts: false', 'all_equipment: false',
                     'equipment_complete: false', 'missing_for_mastery: 1'):
            self.assertIn(fact, parts)
        mastered = inventory(2, 'equipment { item:"/item" xp:900000 }')
        self.assertIn('equipment_complete: true', mastered)
        self.assertIn('missing_for_mastery: 0', mastered)
        self.assertIn('all_parts: false', mastered)
        self.assertIn('all_equipment: true', mastered)
        complete = inventory(3, 'counts { item:"/blade" owned:1 } equipment { item:"/item" xp:1 }')
        self.assertIn('all_parts: true', complete)
        self.assertIn('all_equipment: false', complete)
        self.assertIn('missing_for_mastery: 0', complete)
        self.assertIn('name: "Blade Blueprint"', self.query('read_kiosk {}'))
        self.assertEqual(self.feed.requests.count("/PublicExport/index_en.txt.lzma"), 1)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))

    def test_planner_preserves_relics_when_recipe_evidence_is_unavailable(self):
        self.feed.responses["/PublicExport/Manifest/ExportRecipes_en.json!v1"] = (503, {})
        observe(self.game, 1, [("/T1", 2), ("/blade_bp", 3)])
        for _ in range(2):
            result = self.query('read_relics { planner:true era:"lith" }')
            self.assertIn('name: "Lith A1 Relic"', result)
            self.assertIn('owned: 3', result)
            self.assertNotIn('all_parts:', result)
            self.assertNotIn('missing_for_mastery:', result)
        self.assertEqual(self.feed.requests.count("/PublicExport/Manifest/ExportRecipes_en.json!v1"), 1)

    def test_planner_prices_radiant_upgrades_before_rounding(self):
        self.feed.release.set()
        for grade, chance in (("Exceptional", 49), ("Flawless", 70), ("Radiant", 51)):
            self.feed.items["Relics.json"].append(dict(
                uniqueName="/T1"+grade, name="Lith A1 "+grade,
                rewards=[dict(item=dict(name="Blade Blueprint"), chance=chance),
                         dict(item=dict(name="Forma Blueprint"), chance=100-chance)]))
        read = 'read_relics { planner:true era:"lith" include_unowned:true squad_size:1 '
        passive = self.query(read + '}')
        self.assertNotIn('platinum_gain:', passive)
        self.assertIn('ducat_gain:', passive)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        priced = self.query(read+'fetch_prices:true focus:"/T1" }')
        for field, unit in (("platinum_gain", 16), ("ducat_gain", 100)):
            rates = re.findall(field+r': (\S+)', priced)
            self.assertEqual(len(rates), 3)
            for rate, delta, cost in zip(rates, (.01, .02, -.19), (100, 75, 50)):
                self.assertAlmostEqual(float(rate), delta*unit/cost)

    def test_planner_values_only_the_requested_family_for_the_selected_squad(self):
        self.feed.release.set()
        def planner(squad, extra="", era="all"):
            return self.query(f'read_relics {{ planner:true include_unowned:true era:"{era}" '
                              f'squad_size:{squad} {extra} }}')
        for bad in (0, 5):
            self.assertIn("INVALID", planner(bad))
        focus = 'fetch_prices:true focus:"/T1"'
        self.assertIn("INVALID", planner(4, 'fetch_prices:true'))
        self.assertIn("INVALID", planner(4, 'focus:"/T1"'))
        self.assertIn("INVALID", planner(4, focus, "meso"))
        self.assertIn("INVALID", planner(4, 'fetch_prices:true focus:"/missing"'))
        self.assertIn("INVALID", self.query('read_relics { era:"lith" squad_size:2 }'))
        cold = planner(1)
        self.assertIn("valid_for_ms: 0", cold)
        self.assertIn("ducats: 50", cold)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        for squad, platinum, ducats in ((1, 10, 50), (2, 14, 75), (3, 16, 88), (4, 17, 94)):
            page = planner(squad, focus)
            self.assertIn("Lith A1 Relic", page)
            self.assertNotIn("Lith B2", page)
            self.assertNotIn("Meso", page)
            self.assertIn(f"platinum: {platinum}\n", page)
            self.assertIn(f"ducats: {ducats}\n", page)
            self.assertRegex(page, r"valid_for_ms: [1-9]")
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)

    def test_planner_partial_grade_keeps_no_seller_probability_but_not_upgrade_gain(self):
        self.feed.release.set()
        relics = self.feed.items["Relics.json"]
        relics[0]["rewards"] = [dict(chance=25, item=dict(name="Blade Blueprint")),
                                dict(chance=50, item=dict(name="Forma Blueprint")),
                                dict(chance=25, item=dict(name="Main Blueprint"))]
        relics.append(dict(uniqueName="/T1R", name="Lith A1 Radiant", rewards=[
            dict(chance=100, item=dict(name="Blade Blueprint"))]))
        page = self.query('read_relics { planner:true include_unowned:true era:"lith" '
                          'squad_size:2 fetch_prices:true focus:"/T1" }')
        # Best of two: 18*(1-.75^2) + 2*(.75^2-.25^2) = 8.875.
        self.assertIn("platinum: 9\n", page.split('grade: "Intact"')[1].split("}")[0])
        self.assertIn("platinum: 18\n", page.split('grade: "Radiant"')[1].split("}")[0])
        self.assertNotIn("platinum:", page.split('slug: "main"')[1].split("}")[0])
        self.assertNotIn("platinum_gain:", page)
        self.assertIn("ducat_gain:", page)

    def test_planner_partial_radiant_needs_a_quote_in_each_estimated_grade(self):
        self.feed.release.set()
        relics = self.feed.items["Relics.json"]
        for grade, name in (("Exceptional", "Forma Blueprint"), ("Radiant", "Blade Blueprint")):
            relics.append(dict(uniqueName="/T1"+grade, name="Lith A1 "+grade, rewards=[
                dict(chance=75, item=dict(name=name)), dict(chance=25, item=dict(name="Main Blueprint"))]))
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        page = self.query('read_relics { planner:true include_unowned:true era:"lith" squad_size:1 }')
        row = page.split("items {")[1]
        self.assertIn("platinum: 10\n", row.split('grade: "Intact"')[1].split("}")[0])
        self.assertNotIn("platinum:", row.split('grade: "Exceptional"')[1].split("}")[0])
        self.assertIn("platinum: 14\n", row.split('grade: "Radiant"')[1].split("}")[0])
        self.assertIn("platinum: 14\n", row.split("rewards {")[0])
        self.assertNotIn("platinum_gain:", row)
        self.assertIn("ducat_gain:", row)
        self.assertNotIn("/v2/orders/item/main/top", self.feed.requests)

    def test_planner_prices_every_grade_but_no_other_family_and_no_seller_is_not_zero(self):
        self.feed.release.set()
        self.feed.items["Relics.json"].append(dict(uniqueName="/T1R", name="Lith A1 Radiant", rewards=[
            dict(chance=100, item=dict(name="Main Blueprint", warframeMarket=dict(urlName="main")))]))
        request = 'read_relics { planner:true include_unowned:true era:"lith" fetch_prices:true focus:"/T1" }'
        self.assertIn("INVALID", self.query(request.replace('"/T1"', '"/T1R"')))
        page = self.query(request)
        self.assertIn("grade: \"Radiant\"", page)
        self.assertNotIn("platinum:", page.split('grade: "Radiant"')[1].split("}")[0])
        self.assertIn("platinum: 17", page)
        self.assertEqual(self.feed.requests.count("/v2/orders/item/main/top"), 1)
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)

    def test_only_missing_rewards_trigger_drop_feed_and_incidents_are_independent(self):
        (self.root / "daemon.log.1").write_text("retired event\n")
        (self.root / "daemon.log.0").write_text("older event\n")
        (self.root / "daemon.log").write_bytes(b"\n" * ((1 << 20)-13) + b"recent event\n")
        self.feed.items["Relics.json"][1]["rewards"] = []
        self.feed.items["Relics.json"][2]["rewards"] = [dict(item=dict(name="Bad"), chance=-1)]
        def drop(tier, code, state):
            return dict(tier=tier, relicName=code, state=state,
                        rewards=[dict(itemName="BLADE blueprint", chance=100, rarity="Rare")])
        self.feed.responses["/data/relics.json"] = (200, dict(relics=[
            drop("Lith", "A1", "Intact"), drop("Meso", "A1", "Intact"), drop("Lith", "B2", "Radiant")]))
        observe(self.game, 1, [("/T1", 1), ("/T2", 4), ("/blade_bp", 5)])
        meso = self.query('read_relics { planner:true era:"meso" }')
        for field in ('slug: "blade"', 'item: "/blade_bp"', "owned: 5", "ducats: 100", 'rarity: "Rare"'):
            self.assertIn(field, meso)
        self.assertIn("ducats: 94", n.receive(self.request()))
        self.assertEqual(self.feed.requests.count("/data/relics.json"), 1)
        self.assertTrue((self.root / "warframe/items/relic-drops.json").is_file())
        report = self.query("read_incidents { game:WARFRAME }")
        self.assertIn("service.relic_catalog", report)
        self.assertNotIn("service.relic_drop_fallback", report)
        events = self.query('read_dataset {dataset:"logs" fields:"message" fields:"event" fields:"level"}')
        self.assertIn("service.relic_catalog", events)
        self.assertIn("Missing rewards", events)
        self.assertNotIn("service.relic_drop_fallback", events)
        self.assertIn('text: "warn"', events)
        self.assertEqual((self.root / "daemon.log.1").read_text(), "older event\n")
        self.assertIn("older event", events)
        self.assertIn("recent event", events)
        self.assertNotIn("retired event", events)
        self.assertIn("INVALID", self.query('report_health { build:"x" checks { '
                                           'name:"service.relic_catalog" passed:true } }', self.game))

    def test_unavailable_drops_use_previous_valid_facts_only(self):
        self.feed.items["Relics.json"][1]["rewards"] = []
        self.feed.items["Relics.json"][2]["rewards"] = []
        path = self.root / "warframe/items/relic-drops.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        snapshot = json.dumps(dict(relics=[dict(tier="Meso", relicName="A1", state="Intact",
            rewards=[dict(itemName="Blade Blueprint", chance=100)])]))
        path.write_text(snapshot)
        self.feed.responses["/data/relics.json"] = (503, {})
        observe(self.game, 1, [("/T2", 1), ("/T3", 1)])
        self.assertIn("ducats: 100", n.receive(self.request("meso")))
        self.assertNotIn("ducats:", n.receive(self.request("lith")))
        self.assertIn("service.relic_drop_fallback", self.query("read_incidents { game:WARFRAME }"))
        self.assertEqual(path.read_text(), snapshot)

    def test_ambiguous_drop_rows_do_not_fabricate_rewards(self):
        self.feed.items["Relics.json"] = [dict(uniqueName="/T2", name="Meso A1 Intact", rewards=[])]
        drop = dict(tier="Meso", relicName="A1", state="Intact",
                    rewards=[dict(itemName="Blade Blueprint", chance=100)])
        self.feed.responses["/data/relics.json"] = (200, dict(relics=[drop, drop]))
        self.assertIn("PROVIDER", self.query('read_relics { planner:true include_unowned:true era:"all" }'))
        report = self.query("read_incidents { game:WARFRAME }")
        self.assertIn("service.relic_catalog", report)
        self.assertIn("service.relic_drop_fallback", report)

    def test_bad_partition_cannot_be_published_or_replace_a_valid_file(self):
        self.feed.corrupt = RELIC_FILE
        observe(self.game, 1, [("/T1", 1)])
        self.assertIn("PROVIDER", n.receive(self.request()))
        self.assertFalse((self.root / "warframe" / "items" / "Relics.json").exists())
        self.assertNotIn(ROOT + "Warframes.json", self.feed.requests)

    def test_stock_and_prices_are_distinct(self):
        self.assertIn("INVALID", n.receive(self.request("../bad")))
        self.assertIn("BUSY", n.receive(self.request()))
        observe(self.game, 1, [("/T1", 3)], more=True)
        self.assertIn("BUSY", n.receive(self.request()))
        self.assertFalse(self.feed.requests)
        observe(self.game, 1, [("/T2", 1), ("/Lotus/Types/Items/MiscItems/VoidTearDrop", 84)], part=1)
        data = n.receive(self.request())
        for field in ("traces: 84", "Lith A1 Intact", "owned: 3", "vaulted: true", "ducats: 94",
                      "needs_prices: true"):
            self.assertIn(field, data)
        self.assertIn("platinum: 2", data)  # Only Forma has a known price yet.
        for field in ("Meso", "Lith B2"):
            self.assertNotIn(field, data)
        priced = self.request(prices=True)
        self.assertTrue(self.feed.quoted.wait(3))
        observe(self.game, 2, [("/T1", 2)])
        self.assertIn("owned: 2", n.receive(self.request()))
        self.feed.release.set()
        updated = n.receive(priced)
        self.assertIn("owned: 2", updated)
        self.assertIn("platinum: 17", updated)
        self.assertIn("platinum: 17", n.receive(self.request()))
        self.assertCountEqual(self.feed.requests, [*METADATA, RELIC_FILE, "/v2/items", "/v2/orders/item/blade/top"])
        observe(self.game, 3, [])
        self.assertNotIn("items", n.receive(self.request()))

    def test_selection_ranks_complete_then_partial_quotes_before_unpriced(self):
        self.feed.release.set()
        def drop(chance, slug):
            return dict(chance=chance, item=dict(name=slug.title(), warframeMarket=dict(urlName=slug)))
        self.feed.items["Relics.json"].extend([
            dict(uniqueName="/T4", name="Lith D4 Intact", rewards=[drop(50, "blade"), drop(50, "main")]),
            dict(uniqueName="/T5", name="Lith E5 Intact", rewards=[drop(10, "blade"), drop(90, "main")]),
            dict(uniqueName="/T6", name="Lith F6 Intact", rewards=[drop(100, "main")])])
        observe(self.game, 1, [(f"/T{i}", 1) for i in (3, 4, 5, 6)])
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        page = n.receive(self.request())
        rows = page.split("items {")[1:]
        self.assertEqual(len(rows), 4)
        # Complete Forma (2p), then partial values 18*(1-.5^4) and 18*(1-.9^4).
        for row, name, value in zip(rows, ("B2", "D4", "E5"), (2, 17, 6)):
            self.assertIn(f"Lith {name}", row)
            self.assertIn(f"platinum: {value}\n", row)
        self.assertIn("Lith F6", rows[3])
        self.assertNotIn("platinum:", rows[3])

    def test_close_during_price_fetch_and_reopen(self):
        observe(self.game, 1, [("/T1", 4), ("/T2", 2)])
        selection = self.request(prices=True)
        self.assertTrue(self.feed.quoted.wait(3))
        selection.close()
        self.assertIn("Meso A1", n.receive(self.request("meso")))
        self.feed.release.set()
        self.assertIn("platinum: 17", n.receive(self.request(prices=True)))


class Components(MarketFixture):
    def kiosk_components(self):
        self.feed.items["Components.json"][0].update(name="Chassis", primeSellingPrice=100)
        observation = ('observe_stock { sequence:1 baseline:1 counts { item:"/blade_bp" owned:1 } '
                       'counts { item:"/blade" owned:1 } equipment { item:"/item" xp:900000 } }')
        self.assertIn("published: true", self.query(observation, self.game))
        rows = self.query("read_kiosk {}")
        self.assertIn('name: "First Prime Chassis"', rows)
        self.assertIn('name: "First Prime Chassis Blueprint"', rows)
        self.assertEqual(rows.count("mastered: true"), 2)
        self.assertNotIn("owned: true", rows)
        self.assertNotIn("quote {", rows)
        self.assertNotIn(RELIC_FILE, self.feed.requests)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        return rows

    def test_unlisted_kiosk_badges_survive_missing_market_without_faking_quotes(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[]))
        self.assertNotIn("slug:", self.kiosk_components())
        self.assertIn("PROVIDER", self.query('read_quote { slug:"blade" }'))
        self.assertEqual(self.feed.requests.count("/v2/items"), 1)

    def test_kiosk_ambiguous_trade_paths_keep_catalog_badges_but_no_quote(self):
        item = dict(gameRef="/blade_bp", ducats=100, i18n=dict(en=dict(name="Listing")))
        self.feed.responses["/v2/items"] = (200, dict(data=[dict(item, slug=slug) for slug in ("one", "two")]))
        self.assertNotIn("slug:", self.kiosk_components())

    def test_reward_history_includes_sold_gear_and_pending_recipes_not_spare_parts(self):
        self.feed.items["Warframes.json"][0].update(vaulted=True)
        for seq, (xp, recipe, crafted) in enumerate((
                (899999, "/other_bp", False), (900000, "/other_bp", True),
                (0, "/blade_bp", True), (0, "/item_bp", True), (0, "/other_bp", False)), 1):
            with self.subTest(xp=xp, recipe=recipe):
                update = (f'observe_stock {{ sequence:{seq} baseline:{seq} counts {{ item:"/blade" owned:3 }} '
                          f'profile {{ name:"Pilot" pending:"{recipe}" }} equipment {{ item:"/item" xp:{xp} }} }}')
                self.assertIn("published: true", self.query(update, self.game))
                page = self.query('read_parts { labels:"Blade Blueprint" }')
                self.assertIn("crafted: " + str(crafted).lower(), page)
                self.assertIn("vaulted: true", page)
        self.assertNotIn(RELIC_FILE, self.feed.requests)

    def test_reward_catalog_explicit_false_overrides_market_vault(self):
        self.feed.items["Warframes.json"][0].update(vaulted=False)
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="set", gameRef="/item", tags=["set", "prime"], vaulted=True),
            dict(slug="blade", gameRef="/blade_bp", tags=["prime"], vaulted=True,
                 i18n=dict(en=dict(name="Blade Blueprint")))]))
        observe(self.game, 1, [("/T1", 1)])
        page = self.query('read_parts { labels:"Blade Blueprint" }')
        self.assertIn('set_slug: "set"', page)
        self.assertNotIn("vaulted: true", page)
        self.assertNotIn(RELIC_FILE, self.feed.requests)

    def test_reward_vault_fallback_checks_other_parts_in_available_relics(self):
        self.feed.items["Relics.json"][0]["vaulted"] = False
        observe(self.game, 1, [("/T1", 1)])
        page = self.query('read_parts { labels:"Main Blueprint" }')
        self.assertIn('set_slug: "set"', page)
        self.assertIn(RELIC_FILE, self.feed.requests)
        self.assertNotIn("vaulted: true", page)

    def test_reward_vault_fallback_and_ocr_without_spurious_book_fetch(self):
        observe(self.game, 1, [("/T1", 1)])
        page = self.query('read_parts { labels:"Blad3 Blueprnt" }')
        self.assertIn('name: "Blade Blueprint"', page)
        self.assertIn("vaulted: true", page)
        self.assertIn(RELIC_FILE, self.feed.requests)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))

    def test_reward_ocr_rejects_conflicting_neighbors_and_short_fragments(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug=slug, gameRef="/" + slug, i18n=dict(en=dict(name=name)))
            for slug, name in (("main", "Main Blueprint"), ("rain", "Rain Blueprint"), ("small", "Mains"))]))
        observe(self.game, 1, [("/T1", 1)])
        page = self.query('read_parts { labels:"Pain Blueprint" labels:"Main" fetch_prices:true }')
        self.assertNotIn("slug:", page)
        self.assertEqual(page.count("label:"), 2)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        self.assertIn('slug: "main"', self.query('read_parts { labels:"Main Blueprint" }'))

    def test_membership_and_metadata_are_independent_of_orders(self):
        more = ('observe_stock { sequence:1 baseline:1 more:true counts { item:"/blade_bp" owned:1 } '
                'counts { item:"/blade" owned:1 } counts { item:"/item_bp" owned:1 } }')
        self.assertIn("stock_receipt", self.query(more, self.game))
        self.assertIn("BUSY", self.query("read_kiosk {}"))
        end = ('observe_stock { sequence:1 part:1 baseline:1 '
               'counts { item:"/Lotus/Types/Recipes/Components/FormaBlueprint" owned:4 } '
               'equipment { item:"/item" owned:1 xp:899999 subsumed:true } }')
        self.assertIn("published: true", self.query(end, self.game))
        rows = self.query("read_kiosk {}")
        self.assertIn("forma_blueprints: 4", self.query('read_parts { labels:"Forma Blueprint" }'))
        self.assertEqual(rows.count("parent {"), 2)
        self.assertEqual(rows.count("subsumed: true"), 2)
        self.assertEqual(rows.count('slug: "blade"'), 1)
        self.assertIn('name: "Blade"', rows)
        self.assertIn('name: "Blade Blueprint"', rows)
        self.assertNotIn("mastered: true", rows)
        self.assertNotIn(RELIC_FILE, self.feed.requests)
        self.assertFalse(any("/orders/" in url for url in self.feed.requests))
        self.assertIn("foundry {", self.query("watch_foundry {}"))
        self.assertEqual(self.feed.requests.count("/PublicExport/index_en.txt.lzma"), 1)
        self.assertIn("published: true", self.query(
            'observe_stock { sequence:2 baseline:1 counts { item:"/blade" owned:2 } }', self.game))
        self.assertIn("subsumed: true", self.query("read_kiosk {}"))
        self.assertIn("INVALID", self.query(
            'observe_stock { sequence:3 baseline:1 equipment { item:"/item" xp:900000 } }', self.game))
        self.assertIn("subsumed: true", self.query("read_kiosk {}"))
        parts = self.query('read_parts { labels:"BLADE BLUEPRINT" labels:"not a part" }')
        self.assertIn('set_slug: "set"', parts)
        self.assertIn("forma_blueprints: 0", parts)
        self.assertIn("required: 2", parts)
        self.assertIn("owned: 2", parts)
        self.assertIn('label: "not a part"', parts)
        self.assertIn('needs_prices: true', parts)
        self.assertIn("published: true", self.query(
            'observe_stock { sequence:4 baseline:4 counts { item:"/blade" owned:1 } '
            'equipment { item:"/item" xp:900000 } }', self.game))
        self.assertIn("mastered: true", self.query("read_kiosk {}"))
        self.assertNotIn("subsumed", self.query("read_kiosk {}"))

    def test_orders_join_selection_and_distinguish_empty_failure_and_invalid(self):
        observe(self.game, 1, [("/T1", 1), ("/blade_bp", 2)])
        priced = self.request(prices=True)
        self.assertTrue(self.feed.quoted.wait(3))
        self.assertIn("Blade Blueprint", self.query("read_kiosk {}"))
        second = self.connect()
        second.sendall(n.encode('read_quote { slug:"blade" }'))
        self.feed.release.set()
        self.assertIn("platinum: 18", n.receive(second))
        self.assertIn("platinum: 17", n.receive(priced))
        self.assertEqual(self.feed.requests.count("/v2/orders/item/blade/top"), 1)
        self.assertIn("platinum: 18", self.query("read_kiosk {}"))
        self.assertIn("INVALID", self.query('read_quote { slug:"not_a_listing" }'))
        self.assertIn("INVALID", self.query('read_quote { slug:"../bad" }'))
        empty = self.query('read_quote { slug:"main" }')
        self.assertIn("sale {", empty)
        self.assertNotIn("platinum", empty)
        command = [n.client, "--socket", self.path, "--json", "warframe", "quote"]
        self.assertIsNone(json.loads(subprocess.check_output(command + ["main"], timeout=4))["platinum"])
        self.assertEqual(json.loads(subprocess.check_output(command + ["blade"], timeout=4))["platinum"], 18)
        self.assertIn("PROVIDER", self.query('read_quote { slug:"other" }'))
        self.assertIn("PROVIDER", self.query('read_quote { slug:"other" }'))
        self.assertEqual(self.feed.requests.count("/v2/orders/item/other/top"), 1)


class SelectionPreview(MarketFixture):
    @unittest.skipUnless(preview, "separate companion scenario")
    def test_companion_uses_service_without_legacy_daemon(self):
        self.feed.release.set()
        observe(self.game, 1, [("/T1", 2)])
        target = self.root / "panel.png"
        env = dict(os.environ, RETINUE_SERVICE_SOCKET=self.path, XDG_RUNTIME_DIR=str(self.root),
                   WFCOMPANION_PREVIEW_SIZE="1280X720")
        subprocess.run([preview, "preview", "image", "relic-suggestions", "--era", "lith", target],
                       check=True, timeout=8, env=env)
        self.assertTrue(target.read_bytes().startswith(b"\x89PNG"))
        self.assertIn("/v2/orders/item/blade/top", self.feed.requests)
        if shutil.which("tesseract"):
            fixture = Path(__file__).resolve().parents[2] / "test/wfcompanion/fixtures/relic_selection_lith_2560x1440.jpg"
            scanned = self.root / "scan.png"
            subprocess.run([preview, "preview", "image", "relic-suggestions", "--scan", fixture, scanned],
                           check=True, timeout=8, env=env)
            self.assertEqual(scanned.read_bytes(), target.read_bytes())

            # Replay must reach the interactive surface from the supplied frame,
            # without a live game or a trigger. Do not open the user's display.
            isolated = dict(env, WAYLAND_DISPLAY="absent")
            isolated.pop("WAYLAND_SOCKET", None)
            replay = subprocess.run([preview, "preview", "replay", "--selection", fixture],
                                    capture_output=True, text=True, timeout=8, env=isolated)
            self.assertEqual(replay.returncode, 1, replay.stderr)
            self.assertIn("Wayland connect", replay.stderr)


class MarketQueries(MarketFixture):
    def market_command(self, *args, code=0):
        result = subprocess.run([n.client, "--socket", self.path, "--json", "warframe", *args],
                                text=True, capture_output=True, timeout=8)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return json.loads(result.stdout) if result.stdout else result.stderr

    def test_market_quotes_require_an_explicit_bound_before_order_fetch(self):
        entries = [dict(slug=f"item_{i}", tags=["mod"], maxRank=10,
                        i18n=dict(en=dict(name=f"Offer {20 - i:02d}"))) for i in range(21)]
        self.feed.responses["/v2/items"] = (200, dict(data=[dict(slug="/bad"), *entries]))
        book = "/v2/orders/item/item_19/top"
        self.feed.responses[book] = (200, dict(data=dict(sell=[dict(platinum=13)], buy=[])))
        run = self.market_command
        self.assertIn("--limit", run("market", "tags:mod", "--offset", "20", code=1))
        self.assertIn("100", run("market", "Offer", "--limit", "101", code=1))
        self.assertIn("60", run("market", "Offer", "--ttl", "59", code=1))
        count = run("market", "tag:mod", "--limit", "0")
        self.assertEqual((count["total"], count["rows"]), (21, []))
        for invalid in ("summary_ttl:59", "summary_ttl:60 book {}", "summary_ttl:60 prefetch:true"):
            self.assertIn("INVALID", self.query('read_quote { slug:"item_19" ' + invalid + ' }'))
        self.assertEqual(self.feed.requests, ["/v2/items"])
        page = run("market", "data.tags.0=mod", "--limit", "1", "--offset", "1")
        self.assertEqual((page["total"], page["rows"][0]["slug"]), (21, "item_19"))
        self.assertEqual(self.feed.requests, ["/v2/items", book])

    def test_market_passive_snapshot_refresh_and_failure_are_distinct(self):
        url = "/v2/orders/item/blade/top"
        self.feed.responses[url] = (200, dict(data=dict(
            sell=[dict(platinum=31), dict(platinum=18)], buy=[dict(platinum=3), dict(platinum=6)])))
        run = self.market_command
        empty = run("query", "market", "lowest_sell=null", "--fields", "slug,quoted_at,data.quote")
        self.assertEqual(empty["total"], 4)
        self.assertEqual(empty["rows"][0], dict(slug="blade", quoted_at=None, **{"data.quote": None}))
        self.assertEqual(self.feed.requests, ["/v2/items"])
        prices = run("market", "name~Blueprint", "--ttl", "600")
        blade, main = prices["rows"]
        self.assertEqual((prices["failed"], blade["lowest_sell"], blade["highest_buy"],
                          blade["sell_orders"], blade["buy_orders"], blade["source"]), (0, 18, 6, 2, 2, "provider"))
        self.assertEqual((main["lowest_sell"], main["sell_orders"], main["error"]), (None, 0, None))
        self.assertGreater(main["quoted_at"], 0)
        resume = 'read_dataset {dataset:"market" limit:1 offset:1 expected {epoch:%d revision:%d}}'
        self.assertIn("CONFLICT", self.query(resume % (empty["epoch"], empty["revision"])))
        cached = run("market", "slug=blade")["rows"][0]
        self.assertEqual((cached["source"], cached["quoted_at"]), ("cache", blade["quoted_at"]))
        self.assertEqual(self.feed.requests.count(url), 1)
        self.feed.responses[url] = (200, dict(data=dict(sell=[dict(platinum=20)], buy=[])))
        updated = run("market", "highest_buy>=6", "--refresh")["rows"][0]
        self.assertEqual((updated["source"], updated["lowest_sell"], updated["highest_buy"]), ("provider", 20, None))
        before = list(self.feed.requests)
        now = run("query", "market", "data.quote.lowest_sell=20", "--fields",
                  "data,data.quote,data.quote.lowest_sell,data.i18n.en.name,lowest_sell,highest_buy")
        row, = now["rows"]
        self.assertEqual(row["data"]["quote"], row["data.quote"])
        self.assertEqual(row["data.quote.lowest_sell"], row["lowest_sell"])
        self.assertEqual(row["data.i18n.en.name"], "Blade Blueprint")
        self.assertIsNone(row["highest_buy"])
        self.assertEqual(before, self.feed.requests)
        self.feed.responses[url] = (200, dict(data={}))
        stale = run("market", "slug=blade", "--refresh", code=1)["rows"][0]
        self.assertEqual((stale["source"], stale["lowest_sell"]), ("stale", 20))
        self.assertTrue(stale["error"])
        partial = run("market", "slug=main OR slug=other", "--order", "slug")
        self.assertEqual((partial["failed"], partial["rows"][1]["source"]), (1, "unavailable"))
        self.assertIsNone(partial["rows"][1]["quoted_at"])

    def test_rank_specific_book_is_not_the_public_market_summary(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[dict(
            slug="mod", maxRank=10, i18n=dict(en=dict(name="Test Mod")))]))
        url = "/v2/orders/item/mod/top?rank=10"
        self.feed.responses[url] = (200, dict(data=dict(sell=[dict(platinum=16, rank=10)])))
        self.assertIn("platinum: 16", self.query('read_quote {slug:"mod" book { rank:10 }}'))
        row, = self.market_command("query", "market")["rows"]
        self.assertIsNone(row["lowest_sell"])
        self.assertIsNone(row["quoted_at"])
        self.assertEqual(self.feed.requests, ["/v2/items", url])

    def restart_market(self):
        from unittest.mock import patch
        self.stop()
        self.feed.requests.clear()
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}",
                        NO_PROXY="127.0.0.1"):
            self.start()

    def market_archive(self):
        path, = (self.root / "warframe").glob("market-*.db")
        return path

    def test_restored_market_preserves_age_not_contacts_or_refresh_authority(self):
        import sqlite3
        blade = "/v2/orders/item/blade/top"
        self.feed.responses[blade] = (200, dict(data=dict(
            sell=[dict(platinum=12, user=dict(ingameName="DoNotArchiveThisContact"))], buy=[dict(platinum=5)])))
        run = self.market_command
        self.assertIn("DoNotArchiveThisContact", self.query('read_quote {slug:"blade" book {}}'))
        initial = run("market", "name~Blueprint", "--ttl", "600")["rows"]
        self.stop()
        file = self.market_archive()
        self.assertEqual(file.stat().st_mode & 0o777, 0o600)
        self.assertNotIn(b"DoNotArchiveThisContact", file.read_bytes())
        self.feed.responses["/v2/items"] = (503, {})
        self.feed.responses[blade] = (503, {})
        self.restart_market()
        self.assertEqual(run("query", "market", "data.quote.highest_buy=5")["total"], 1)
        rows = run("market", "name~Blueprint", "--ttl", "600")["rows"]
        self.assertEqual([row["quoted_at"] for row in rows], [row["quoted_at"] for row in initial])
        self.assertEqual([(row["source"], row["lowest_sell"], row["sell_orders"]) for row in rows],
                         [("cache", 12, 1), ("cache", None, 0)])
        self.assertEqual(self.feed.requests, [])
        self.assertIn("PROVIDER", self.query('read_quote {slug:"blade" book {}}'))
        self.assertEqual(self.feed.requests, [blade])
        self.restart_market()
        stale, = run("market", "slug=blade", "--refresh", code=1)["rows"]
        self.assertEqual((stale["source"], stale["lowest_sell"]), ("stale", 12))
        self.assertEqual(self.feed.requests, [blade])
        self.stop()
        with sqlite3.connect(file) as db:
            db.execute("UPDATE catalog SET observed=1000")
            db.execute("UPDATE summary SET observed=2000 WHERE item='blade'")
        self.restart_market()
        page = run("query", "market", "slug=blade", "--fields", "quoted_at,lowest_sell")
        self.assertEqual(page["stale_observed_ms"], 1000)
        self.assertEqual(page["rows"], [dict(quoted_at=2000, lowest_sell=12)])
        self.assertEqual(self.feed.requests, ["/v2/items"])
        stale, = run("market", "slug=blade", "--ttl", "600", code=1)["rows"]
        self.assertEqual((stale["source"], stale["quoted_at"]), ("stale", 2000))
        self.assertEqual(self.feed.requests, ["/v2/items", blade])
        del self.feed.responses["/v2/items"]
        self.restart_market()
        page = run("query", "market", "slug=blade", "--fields", "quoted_at")
        self.assertNotIn("stale_observed_ms", page)
        self.assertEqual(page["rows"], [dict(quoted_at=2000)])
        self.stop()
        with sqlite3.connect(file) as db:
            db.execute("UPDATE catalog SET observed=1000")
        self.feed.responses["/v2/items"] = (200, dict(data=[dict(slug="blade", gameRef="/new")]))
        self.restart_market()
        self.assertIsNone(run("query", "market")["rows"][0]["quoted_at"])
        self.restart_market()
        self.assertIsNone(run("query", "market")["rows"][0]["quoted_at"])
        self.assertFalse(self.feed.requests)

    def test_archive_retains_ranked_estimate_but_never_replays_a_book(self):
        import sqlite3
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="mod", gameRef="/mod", maxRank=5, i18n=dict(en=dict(name="Example Mod")))]))
        url = "/v2/orders/item/mod/top?rank=0"
        self.feed.responses[url] = (200, dict(data=dict(sell=[dict(platinum=19, rank=0)])))
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 profile {name:"Pilot"} equipment {item:"/item"} upgrades_observed:true
            upgrades {item:"/mod" rank:0 owned:1} upgrades {item:"/mod" rank:2 owned:1}
        }''', self.game))
        self.assertIn("platinum: 19", self.appraisal()("UPGRADES", "/mod#0"))
        self.stop()
        with sqlite3.connect(self.market_archive()) as db:
            db.execute("UPDATE summary SET observed=2000")
        self.feed.responses[url] = (503, {})
        self.restart_market()
        read = self.appraisal()
        baseline = read("UPGRADES")
        self.assertEqual(baseline.count("platinum: 19"), 1)
        self.assertNotIn("valid_for_ms:", baseline)
        self.assertIsNone(self.market_command("query", "market")["rows"][0]["quoted_at"])
        self.assertFalse(any("/orders/" in item for item in self.feed.requests))
        self.assertIn("platinum: 19", read("UPGRADES", "/mod#0"))
        self.assertIn("PROVIDER", self.query('read_quote {slug:"mod" book {rank:0}}'))
        self.assertEqual(self.feed.requests.count(url), 1)

    def test_invalid_or_unwritable_market_cache_does_not_block_public_reads(self):
        import sqlite3
        self.feed.release.set()
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.stop()
        archive = self.market_archive()
        with sqlite3.connect(archive) as db:
            self.assertEqual(db.execute("PRAGMA journal_mode").fetchone(), ("delete",))
            self.assertEqual(db.execute("PRAGMA quick_check").fetchone(), ("ok",))
            db.execute("UPDATE catalog SET body=?", (b'{"data":[{"slug":"wrong"}]}',))
        self.feed.responses["/v2/items"] = (503, {})
        self.restart_market()
        self.assertIn("PROVIDER", self.query('read_dataset {dataset:"market"}'))
        self.stop()
        archive.write_bytes(b"invalid")
        del self.feed.responses["/v2/items"]
        self.restart_market()
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.restart_market()
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.assertEqual(self.feed.requests, [])
        self.stop()
        archive.unlink()
        archive.mkdir()
        self.restart_market()
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.assertTrue(archive.is_dir())

    def test_market_terms_tag_membership_and_missing_values(self):
        self.feed.responses["/v2/items"] = (200, dict(data=[
            dict(slug="first", tags=["Weapon", "prime", "dual blades"], ducats=0,
                 i18n=dict(en=dict(name="Alpha"), fr=dict(name="Etincelle"))),
            dict(slug="second", tags=["weapon", "primed"], id="provider", ducats=42),
            dict(slug="third", tags=[]),
            dict(slug="fourth", tags=["arcane"]),
        ]))
        run = self.market_command
        fields = {f["name"]: f for f in run("datasets", "market")["fields"]}
        self.assertEqual(fields["tags"]["colon"], "contains")
        self.assertEqual(fields["ducats"]["colon"], "equals")
        self.assertTrue(fields["ducats"]["nullable"])

        def matching(expr, order="slug"):
            rows = run("query", "market", expr, "--order", order, "--fields", "slug")["rows"]
            return [r["slug"] for r in rows]

        self.assertEqual(matching("tag=PRIME"), ["first"])
        self.assertEqual(matching('tags="dual blades"'), ["first"])
        self.assertEqual(matching('tags~"weapon prime"'), [])
        self.assertEqual(matching("tags:prime"), ["first", "second"])
        self.assertEqual(matching("tag!=prime|primed"), ["fourth", "third"])
        self.assertEqual(matching("tags=null"), ["third"])
        self.assertEqual(matching("tag=weapon NOT tags=prime"), ["second"])
        self.assertEqual(matching("type=market_item", "tag,-slug"), ["fourth", "second", "first", "third"])
        self.assertEqual(matching("Etincelle"), ["first"])
        self.assertEqual(matching("name:alp AND data.i18n.fr.name:tin"), ["first"])
        self.assertEqual(matching("id=first"), ["first"])
        self.assertEqual(matching("id=second"), [])
        self.assertEqual(matching("ducats=0"), ["first"])
        self.assertEqual(matching("ducats=null"), ["fourth", "third"])
        row, = run("query", "market", "id=provider", "--fields", "tags,data.tags")["rows"]
        self.assertEqual(row, {"tags": "weapon primed", "data.tags": ["weapon", "primed"]})
        self.assertEqual(run("market", "tag=weapon", "--limit", "0")["total"], 2)
        self.assertEqual(self.feed.requests, ["/v2/items"])

    def test_published_quotes_do_not_wait_for_archive_and_shutdown_drains_in_order(self):
        import errno
        import fcntl
        import signal

        # Recover a catalog without any open writers, then prevent the next
        # archive writer from opening the file until both replies have arrived.
        self.market_command("query", "market")
        self.restart_market()
        self.market_command("query", "market")
        self.assertFalse(self.feed.requests)
        self.feed.release.set()
        self.feed.responses["/v2/orders/item/main/top"] = (200, dict(data=dict(sell=[dict(platinum=7)])))
        old = signal.signal(signal.SIGIO, signal.SIG_IGN)
        self.addCleanup(signal.signal, signal.SIGIO, old)
        with self.market_archive().open("rb") as archive:
            try:
                fcntl.fcntl(archive, fcntl.F_SETLEASE, fcntl.F_RDLCK)
            except OSError as exc:
                if exc.errno in (errno.EINVAL, errno.EPERM, errno.EOPNOTSUPP):
                    self.skipTest("file leases unavailable on this filesystem")
                raise
            self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
            self.assertIn("platinum: 7", self.query('read_quote {slug:"main"}'))
            self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.restart_market()
        self.assertIn("platinum: 18", self.query('read_quote {slug:"blade"}'))
        self.assertIn("platinum: 7", self.query('read_quote {slug:"main"}'))
        self.assertFalse(self.feed.requests)


if __name__ == "__main__":
    unittest.main(argv=[__file__, *cases])
