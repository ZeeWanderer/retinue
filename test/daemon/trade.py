"""PoE2 public trade products against an isolated, recorded provider contract."""
import base64
import gzip
import json
import os
import re
import subprocess
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import notifications as n
from exile import publish, sample
from foundry import attach


def choices(group, name, *items):
    return {"id": group + "_filters", "filters": [
        {"id": name, "option": {"options": [dict(id=v, text=v.title()) for v in items]}}]}


METADATA = {
    "leagues": [dict(id="Standard", text="Standard"), dict(id="Test", text="Test"),
                dict(id="Other", text="Other", realm="poe1")],
    "filters": [choices("type", "rarity", "rare", "magic", "unique"),
                choices("status", "status", "securable", "online"),
                choices("trade", "price", "exalted", "divine"), choices("trade", "indexed", "1day")],
    "items": [dict(id="armour", entries=[dict(type="Runeforged Explorer Armour")]),
              dict(id="weapon", entries=[dict(type="Short Bow"),
                   dict(type="Runemastered Ironhead Spear", name="Tyranny's Grip", flags=dict(unique=True))]),
              dict(id="gem", entries=[dict(type="Tame Beast")]),
              dict(id="accessory", entries=[dict(type="Gold Ring"), dict(type="Ring"), dict(type="Charm"),
                    dict(type="Pearl Ring"), dict(type="Pearl Ring", name="North", flags=dict(unique=True)),
                    dict(type="Pearl Ring", name="South", flags=dict(unique=True)),
                    dict(type="Pearl Ring", name="South", flags=dict(unique=True)),
                    dict(type="Gold Ring", name="Spark", flags=dict(unique=True))])],
    "stats": [dict(id="explicit", entries=[
        dict(id="explicit.life", text="+# to maximum [Life]"),
        dict(id="explicit.rate", text="Gain # Life every 5 seconds"),
        dict(id="explicit.movement", text="#% increased Movement Speed"),
        dict(id="explicit.spirit", text="+# to Spirit"),
        dict(id="explicit.stat_3484657501", text="+# to Armour"),
        dict(id="explicit.stat_809229260", text="+# to Armour (Local)"),
        dict(id="explicit.multi", text="Adds # to # Cold Damage\nGain # Armour"),
        dict(id="explicit.option", text="Aspect", option=dict(options=[
            dict(id=7, text="Number"), dict(id="7", text="Name")]))]),
        dict(id="desecrated", entries=[dict(id="desecrated.spirit", text="+# to Spirit"),
            dict(id="desecrated.life", text="+# to Dexterity")])],
    "static": [dict(label="Orbs", entries=[dict(id="divine", text="Divine Orb"),
                                           dict(id="annul", text="Orb of Annulment"),
                                           dict(id="chance-shard", text="Chance Shard"),
                                           dict(id="chaos", text="Chaos Orb"),
                                           dict(id="exalted", text="Exalted Orb", image="/gen/image/example.png")])],
}

ITEM = """Item Class: Rings
Rarity: Rare
Gloom Band
Gold Ring
--------
Item Level: 80
--------
{ Prefix Modifier "Healthy" (Tier: 2) \u2014 Life }
+82(70-89) to maximum Life
--------
Note: not-a-provider-field"""

BASE = 'base:"Gold Ring" league:"Standard"'
MARKET = 'groups { mode:"and" filters {id:"explicit.option" option:"n:7"} }'


def entry(key):
    if key == "gem":
        return dict(id=key, listing=dict(type="whisper", indexed="2026-01-01T00:00:00Z",
                                        price=dict(amount=3, currency="exalted"), account=dict(name="Gem")),
                    item=dict(baseType="Skill", frameType=4, sockets=[{}, {}],
                              properties=[dict(name="Item Class", type=109, values=[["Skill Gems", 0]]),
                                          dict(name="Level", type=5, values=[["17 (Max)", 0]]),
                                          dict(name="Quality", values=[["+15%", 0]])],
                              requirements=[dict(name="Level", values=[["72", 0]])],
                              extended=dict(hashes=dict(explicit=[["explicit.life"], ["explicit.life"]]))))
    if key in ("weapon", "modifiable"):
        return dict(id=key, listing=dict(type="secure", indexed="bad timestamp",
                                        price=dict(amount=5, currency="divine"), account=dict(name="Bow")),
                    item=dict(baseType="Bow", typeLine="Long Bow", frameType=3, corrupted=key == "weapon", mutated=True,
                              requirements=[dict(name="Level", values=[["65", 0]]),
                                            dict(name="Dex", displayMode=1, values=[["72", 0]])],
                              properties=[dict(name="Physical Damage", values=[["10-30", 1]]),
                                          dict(name="Attacks per Second", values=[["1.5", 0]])],
                              extended=dict(hashes=dict(explicit=[["explicit.life"], []]))))
    return dict(id=key, listing=dict(price=dict(amount=3, currency="exalted"), account=dict(name="Seller")),
                item=dict(baseType="Gold Ring", name="Band", ilvl=80, frameType=2,
                          explicitMods=["+82 to maximum Life"]))


class Provider(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, obj, status=200, quota=False):
        data = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        if status == 429:
            self.send_header("Retry-After", "25")
        if quota:
            self.send_header("X-Rate-Limit-Policy", "shared")
            self.send_header("X-Rate-Limit-Rules", "IP")
            self.send_header("X-Rate-Limit-IP", "4:10:60,8:20:60")
            self.send_header("X-Rate-Limit-IP-State", "3:10:0,3:20:0")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.server.gets.append(self.path)
        if self.path.startswith("/poe2/"):
            self.server.enriching.set()
            self.server.release.wait(6)
            if self.path.endswith("base_items.min.json"):
                return self.reply({"ring": dict(name="Gold Ring", item_class="Ring", domain="item", tags=["ring"]),
                                   "radius": dict(name="Emerald", item_class="Jewel", domain="item", tags=["radius_jewel"]),
                                   "map": dict(name="Waystone", item_class="Map", domain="map", tags=["map"])})
            if self.path.endswith("mods.min.json"):
                def affix(name, domain, tag, family, level, weights=None):
                    return dict(name=name, type=family, domain=domain, required_level=level, generation_type="prefix",
                                spawn_weights=weights or [dict(tag=tag, weight=1)], stats=[dict(id="base_maximum_life")])
                return self.reply({
                    **{str(i): affix("Healthy" if i == 8 else f"Other{i}", "item", "ring", "Life", 5*i)
                       for i in range(10)},
                    "map": affix("Danger", "map", "map", "MapFamily", 1),
                    "vetoed": affix("Danger", "map", "map", "OtherFamily", 1,
                                    [dict(tag="map", weight=0), dict(tag="map", weight=1)]),
                    "monster": affix("Danger", "monster", "map", "MonsterFamily", 1)})
            if self.path.endswith("stat_descriptions.min.json"):
                return self.reply([dict(ids=["base_maximum_life"])])
            return self.reply({}, 404)
        if self.path.startswith("/api/trade2/data/"):
            section = self.path.split("/")[-1]
            if section == self.server.broken_catalog:
                return self.reply({}, 503)
            rows = METADATA[section]
            if section == "stats" and self.server.pseudo:
                rows = rows + [dict(id="pseudo", entries=self.server.pseudo)]
            return self.reply(dict(result=rows))
        if self.path.startswith("/api/trade2/fetch/"):
            if self.server.page_error:
                return self.reply(self.server.error_body, self.server.page_error)
            if self.server.malformed_page:
                return self.reply({"result": False})
            ids = self.path.split("/")[-1].split("?")[0].split(",")
            return self.reply(dict(result=[entry(key) for key in reversed(ids) if key != "gone"]))
        if self.path.startswith("/cx2/v2/"):
            now = int(time.time() * 1000)
            return self.reply(dict(updatedAt=now, sourceLeague=self.server.league, timestamps=[now-300, now-100],
                                   prices={"divine": {"exalted": [[1, 91, 3], [0, 90, 2]]},
                                           "chaos": {"divine": [[1, 2, 4]], "exalted": [[1, 3, 4]]},
                                           "annul": {"divine": [[1, 2, 3]]},
                                           "chance": {"exalted": [[1, 1, 3]]},
                                           "chance-shard": {"exalted": [[1, 5, 4]]}}))
        self.reply({}, 404)

    def do_POST(self):
        data = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.posts.append((self.path, data))
        if self.path == "/api/item/price":
            if self.server.estimate_error:
                return self.reply(self.server.error_body, self.server.estimate_error)
            result = dict(predicted_price=8, predicted_price_low=7, predicted_price_high=9,
                          predicted_price_confidence=75)
            if data.get("includeQueryFeatures"):
                result["query_features"] = [
                    dict(stat_ids=["explicit.life"], log_price_effect=1),
                    dict(stat_ids=["explicit.stat_3484657501"], log_price_effect=2),
                    dict(key="stat:explicit.life", log_price_effect=0.5),
                    dict(stat_ids=["unknown"], log_price_effect=-2),
                ]
            return self.reply(dict(results=[result]))
        if self.path.startswith("/api/trade2/exchange/"):
            if self.server.sellers is not None:
                return self.reply(dict(result=self.server.sellers, total=len(self.server.sellers), id="Exchange"))
            offer = dict(exchange=dict(currency="exalted", amount=40), item=dict(currency="divine", amount=2, stock=5))
            seller = dict(id="a", listing=dict(account=dict(name="Seller"), offers=[offer]))
            return self.reply(dict(result={"a": seller}, total=1, id="Exchange"))
        if not self.path.startswith("/api/trade2/search/"):
            return self.reply({}, 404)
        self.server.entered.set()
        self.server.resume.wait(6)
        if self.server.fail == -1:
            self.close_connection = True
            return
        if self.server.fail:
            return self.reply(self.server.error_body, self.server.fail)
        ids = self.server.listing_ids.copy()
        if data["sort"].get("price") == "desc":
            ids.reverse()
        self.reply(dict(id=self.server.search_id, total=3, result=ids), quota=self.server.quota)


def message(op, revision=1):
    return n.encode("trade {revision:" + str(revision) + " " + op + "}")


def handle(reply):
    return int(re.search(r"handle: (\d+)", reply)[1])


def search(draft=BASE, extra=""):
    return "search { draft {" + draft + "} " + extra + "}"


class Trade(n.Harness, unittest.TestCase):
    def setUp(self):
        self.feed = ThreadingHTTPServer(("127.0.0.1", 0), Provider)
        self.feed.pseudo = []
        self.feed.gets = []
        self.feed.posts = []
        self.feed.quota = False
        self.feed.search_id = "Search"
        self.feed.sellers = None
        self.feed.listing_ids = ["a", "gone", "b"]
        self.feed.malformed_page = False
        self.feed.fail = 0
        self.feed.page_error = self.feed.estimate_error = 0
        self.feed.broken_catalog = None
        self.feed.error_body = {}
        self.feed.league = "Standard"
        self.feed.entered = threading.Event()
        self.feed.resume = threading.Event()
        self.feed.resume.set()
        self.feed.enriching = threading.Event()
        self.feed.release = threading.Event()
        self.feed.release.set()
        self.addCleanup(self.feed.release.set)
        threading.Thread(target=self.feed.serve_forever, args=(0.02,), daemon=True).start()
        self.addCleanup(self.feed.server_close)
        self.addCleanup(self.feed.shutdown)
        self.addCleanup(self.feed.resume.set)
        super().setUp()

    def start(self):
        env = dict(os.environ, RETINUE_TEST_POE2_PORT=str(self.feed.server_port), NO_PROXY="127.0.0.1")
        self.server = n.start_daemon(self.root, env=env)

    def query(self, op, revision=1):
        with self.connect() as peer:
            peer.sendall(message(op, revision))
            return n.receive(peer, 4 << 20)

    def page(self, reply):
        return self.query("page {handle:" + str(handle(reply)) + "}")

    def trade_failures(self):
        env = dict(os.environ, HOME=str(self.root), XDG_STATE_HOME=str(self.root / "state"),
                   XDG_CACHE_HOME=str(self.root / "cache"))
        run = subprocess.run([n.client, "--json", "--socket", self.path, "poe2", "doctor"],
                             capture_output=True, env=env, timeout=5)
        checks = json.loads(run.stdout)["checks"]
        return {row["name"]: row["detail"] for row in checks
                if row["source"] == "history" and row["name"].startswith("service.trade.")}

    def test_encoded_search_id_is_opaque_through_paging_and_reuse(self):
        identifier = self.feed.search_id = "H4sIA" + "AB-_" * 156
        item = ("Item Class: Body Armours\nRarity: Rare\nSorrow Shroud\nRuneforged Explorer Armour\n"
                "--------\nRunic Ward: 89 (augmented)\nQuality: +20%\n--------\nRequires: Level 33, 31 Str, 31 Dex\n--------\nItem Level: 38")
        result = self.query("inspect {evaluate:true text:" + json.dumps(item) + "}")
        self.assertIn('id: "property.ward"', result)
        self.assertIn('text: "Runic Ward: 89"', result)
        self.assertIn('modifier: 0', result)
        self.assertIn('kind: 1', result)
        for value in ('Level: 33', '31 Str', '31 Dex'):
            self.assertIn('text: "' + value + '"', result)
        self.assertIn('conditions: "Modifiable"', result)
        draft = ('copied_item:' + json.dumps(item) + ' conditions:"Modifiable"'
                 ' groups { mode:"and" filters {id:"property.ward" bounds {min:89} }'
                 ' filters {id:"property.lvl" bounds {max:33}} filters {id:"property.str" bounds {min:31}} }')
        first = self.query(search(draft))
        self.assertIn('search_id: "' + identifier + '"', first)
        self.assertIn('/Standard/' + identifier + '"', first)
        self.assertEqual(self.feed.posts[-1][1]["query"]["filters"]["equipment_filters"]["filters"]["ward"], {"min": 89})
        misc = self.feed.posts[-1][1]["query"]["filters"]["misc_filters"]["filters"]
        req = self.feed.posts[-1][1]["query"]["filters"]["req_filters"]["filters"]
        self.assertEqual(req, {"lvl": {"max": 33}, "str": {"min": 31}})
        self.assertEqual(misc, {k: {"option": "false"} for k in ("corrupted", "twice_corrupted", "mirrored", "sanctified")})
        self.assertEqual(handle(self.query(search(draft))), handle(first))
        self.assertIn('id: "a"', self.page(first))
        self.assertIn("?query=" + identifier + "&realm=poe2", self.feed.gets[-1])
        disabled = draft.replace("bounds", "disabled:true bounds")
        self.assertIn("search_id:", self.query(search(disabled)))
        self.assertNotIn("equipment_filters", self.feed.posts[-1][1]["query"]["filters"])
        self.assertIn("search_id:", self.query(search(disabled.replace("property.ward", "property.retired"))))
        self.assertFalse(self.trade_failures())
        self.assertIn("invalid_filters", self.query(search(draft.replace("property.ward", "property.retired"))))

    def test_search_and_listing_incidents_require_matching_fresh_evidence(self):
        self.query(search())
        for bad in ("x" * 300 + "&realm=wrong", "x" * 16384):
            self.feed.search_id = bad
            self.assertIn("invalid_response", self.query(search(BASE, "refresh:true")))
        self.assertIn("search_id:", self.query(search()))  # cache is not a provider retry
        issues = self.trade_failures()
        self.assertIn("Invalid trade search ID", issues["service.trade.market.search"])
        self.assertNotIn("realm", str(issues))
        self.feed.search_id = "Valid"
        self.feed.listing_ids = ["a" * 300]
        self.assertIn("invalid_response", self.query(search(BASE, "refresh:true")))
        self.assertIn("Invalid trade result list", self.trade_failures()["service.trade.market.search"])
        self.feed.listing_ids = ["a"]
        reply = self.query(search(BASE, "refresh:true"))
        self.feed.malformed_page = True
        self.assertIn("invalid_response", self.page(reply))
        self.assertEqual(set(self.trade_failures()), {"service.trade.market.fetch"})
        self.feed.malformed_page = False
        self.assertIn('id: "a"', self.page(reply))
        self.assertFalse(self.trade_failures())

    def history(self, prefix="service.trade"):
        data = subprocess.check_output([n.client, "--json", "--socket", self.path, "poe2",
                                        "incidents", "--history", "--check", prefix], timeout=5)
        return json.loads(data)["issues"]

    def test_provider_failure_retains_classification_not_payload_and_only_matching_retries_resolve(self):
        draft = "copied_item:" + json.dumps(ITEM)
        self.feed.fail = 400
        self.feed.error_body = {"error": {"code": 2, "message": "Invalid query"}}
        for _ in range(2):
            self.assertIn("provider_unavailable", self.query(search(draft)))
        self.feed.fail = 503
        self.feed.error_body = {"error": {"code": 3, "message": "Invalid query: PRIVATE-ECHO " + ITEM}}
        self.assertIn("provider_unavailable", self.query(search(draft)))
        self.feed.fail = 0
        self.assertIn("search_id", self.query(search()))
        self.assertEqual(set(self.trade_failures()), {"service.trade.evaluate.search"})
        [row] = self.history()
        self.assertFalse(row["resolved"])
        self.assertEqual((row["application"], row["count"]), ("daemon", 3))
        self.assertIn("HTTP 503; provider code 3", row["detail"])
        [old] = row["previous"]
        self.assertEqual(old["report"], 2)
        self.assertIn("HTTP 400; provider code 2; Invalid query", old["detail"])
        self.assertNotIn("PRIVATE-ECHO", str(row))
        self.assertNotIn("Gloom Band", str(row))
        self.assertNotIn("/api/", str(row))
        self.assertIn("search_id", self.query(search(draft, "refresh:true")))
        self.assertFalse(self.trade_failures())
        [closed] = self.history("service.trade.evaluate")
        self.assertTrue(closed["resolved"])
        self.assertEqual(closed["previous"], [old])
        self.assertEqual(self.history("service.trade.market"), [])

    def test_disconnected_search_and_failed_page_have_distinct_recoveries(self):
        self.feed.fail = -1
        self.assertIn("provider_unavailable", self.query(search()))
        self.assertIn("curl ", self.trade_failures()["service.trade.market.search"])
        self.feed.fail = 0
        result = self.query(search())
        self.feed.page_error = 502
        self.assertIn("provider_unavailable", self.page(result))
        issues = self.trade_failures()
        self.assertEqual(set(issues), {"service.trade.market.fetch"})
        self.assertIn("HTTP 502", issues["service.trade.market.fetch"])
        self.feed.page_error = 0
        self.assertIn('id: "a"', self.page(result))
        self.assertFalse(self.trade_failures())
        self.assertEqual(len(self.history()), 2)

    def test_price_estimate_failure_does_not_clear_on_search(self):
        estimate = "estimate {text:" + json.dumps(ITEM) + "}"
        self.feed.estimate_error = 500
        self.assertIn("provider_unavailable", self.query(estimate))
        self.assertIn("search_id", self.query(search()))
        self.assertIn("HTTP 500", self.trade_failures()["service.trade.estimate"])
        self.feed.estimate_error = 0
        self.assertIn("value: 8", self.query(estimate))
        self.assertFalse(self.trade_failures())

    def test_catalog_failure_is_not_a_bad_filter(self):
        self.feed.broken_catalog = "items"
        self.query(search())
        failures = self.trade_failures()
        self.assertEqual(set(failures), {"service.trade.catalog.items"})
        self.assertIn("HTTP 503", failures["service.trade.catalog.items"])

    def test_filter_failure_keeps_its_origin_and_never_saves_item_text(self):
        draft = "copied_item:" + json.dumps(ITEM)
        self.assertIn("invalid_filters", self.query(search(draft + " " + MARKET)))
        self.assertIn("invalid_filters", self.query(search(BASE + ' status:"unknown"')))
        issues = self.trade_failures()
        self.assertEqual(set(issues), {"service.trade.evaluate_filters", "service.trade.market_filters"})
        self.assertNotIn("Gloom Band", str(issues))
        self.query(search())
        self.assertEqual(set(self.trade_failures()), {"service.trade.evaluate_filters"})
        self.query(search(draft))
        self.assertFalse(self.trade_failures())

    def test_stash_types_resolve_complete_unambiguous_bases_without_a_league(self):
        rows = self.query('catalog {section:"item_bases" ids:"Frost Gold Ring of Ice" '
                          'ids:"Charm Ring" ids:"Ringing" ids:"Unknown"}')
        self.assertIn('label: "Gold Ring"', rows)
        self.assertIn('id: "Frost Gold Ring of Ice"', rows)
        self.assertNotIn('Charm Ring', rows)
        self.assertNotIn('Ringing', rows)
        self.assertNotIn('Unknown', rows)
        self.assertEqual([p.split("/")[-1] for p in self.feed.gets], ["items"])

    def test_finder_ranks_bases_before_paging_and_keeps_unique_names_distinct(self):
        def find(section, needle, page=""):
            return self.query(f'catalog {{section:"{section}" contains:"{needle}" {page}}}')

        first = find("items", "Ring", "limit:1")
        self.assertIn('id: "Ring"', first)
        self.assertIn('next: 1', first)
        self.assertIn('total: 3', first)
        rest = find("items", "Ring", "offset:1 limit:2")
        self.assertLess(rest.index('id: "Gold Ring"'), rest.index('id: "Pearl Ring"'))
        self.assertNotIn("next:", rest)
        self.assertIn(r'"Tyranny\'s Grip"', find("items", "tyrannysGRIP"))
        self.assertIn('id: "Gold Ring"', find("items", "ring GoLd"))
        self.assertIn('id: "explicit.life"', find("stats", "life  explicit max"))
        self.assertIn('id: "desecrated.spirit"', find("stats", "Spirit desecrated"))
        self.assertIn('id: "annul"', find("currencies", "annu orb"))
        self.assertNotIn('id: "exalted"', find("currencies", "annu orb"))
        self.assertFalse(self.feed.posts)

    def test_exchange_metadata_limit_includes_both_sides_of_a_saved_search(self):
        ids = 'ids:"divine" ' + ' '.join(f'ids:"other{i}"' for i in range(62)) + ' ids:"exalted"'
        rows = self.query('catalog {section:"currencies" ' + ids + '}')
        self.assertIn('label: "Divine Orb"', rows)
        self.assertIn('label: "Exalted Orb"', rows)
        self.assertIn("INVALID", self.query('catalog {section:"currencies" ' + ids + ' ids:"chaos"}'))

    def test_listing_art_uses_scoped_currency_ids_without_a_second_search(self):
        rows = self.query('catalog {section:"currencies" ids:"exalted" ids:"missing"}')
        self.assertIn('total: 1', rows)
        self.assertIn('icon: "/gen/image/example.png"', rows)
        self.assertNotIn('id: "chaos"', rows)
        self.assertEqual([p.split("/")[-1] for p in self.feed.gets], ["static"])
        self.assertEqual(self.feed.posts, [])

    def test_saved_market_stat_lookup_is_bounded_to_requested_ids(self):
        rows = self.query('catalog {section:"stats" ids:"explicit.option" ids:"gone" ids:"explicit.life"}')
        self.assertIn('total: 2', rows)
        self.assertIn('id: "explicit.life"', rows)
        self.assertIn('id: "n:7"', rows)
        self.assertNotIn('id: "explicit.rate"', rows)
        self.assertEqual([p.split("/")[-1] for p in self.feed.gets], ["stats"])
        self.assertEqual(self.feed.posts, [])

    def test_local_only_and_league(self):
        peer = self.connect()
        self.assertIn("POE2", attach(peer, game="POE2"))
        self.assertIn("receipt {", publish(peer, sample(1)))
        read = "inspect {text:" + json.dumps(ITEM) + "}"
        self.assertIn('tier: 2', self.query(read))
        self.assertIn('invalid_item', self.query('inspect {text:"not an item"}'))
        self.assertEqual(self.feed.gets, [])
        menu = self.query('catalog {section:"leagues" limit:1}')
        self.assertIn('league: "Test"', menu)
        self.assertIn('total: 2', menu)
        self.assertIn('next: 1', menu)
        self.assertIn('league: "Standard"', self.query(search()))
        self.assertIn('league: "Test"', self.query('catalog {section:"leagues"}'))
        self.assertIn('invalid_league', self.query(search('league:"Other" base:"Gold Ring"')))
        self.assertEqual(len(self.feed.posts), 1)

    def test_evaluate_rolls_and_prediction(self):
        item = ITEM.replace("--------\nNote:", "Gain 12(10-15) Life every 5 seconds\n"
                            "12% reduced Movement Speed\nAdds 4 to 8 Cold Damage\nGain 6 Armour\n--------\nNote:")
        result = self.query("inspect { evaluate:true text:" + json.dumps(item) + "}")
        self.assertIn("prediction_available: true", result)
        self.assertNotIn("prediction_available", self.query("inspect {text:" + json.dumps(item) + "}"))
        unknown = ITEM.replace("Rings", "Unavailable Class").replace("Gold Ring", "Pearl Ring")
        for bad in (ITEM + "\n--------\nUnidentified", unknown):
            response = self.query("inspect {evaluate:true text:" + json.dumps(bad) + "}")
            self.assertIn('rarity: "Rare"', response)
            self.assertNotIn("prediction_available", response)
        for value in ['id: "explicit.life"', 'value: 82', 'min: 70', 'max: 89', 'tier: 2',
                      'id: "explicit.rate"', 'value: 12', 'value: -12', 'id: "explicit.multi"']:
            self.assertIn(value, result)
        self.assertNotIn("not-a-provider-field", result)
        self.assertFalse(self.feed.posts)
        result = self.query("estimate { text:" + json.dumps(ITEM) + "}")
        self.assertIn('value: 8', result)
        self.assertIn('low: 7', result)
        self.assertIn("confidence: 75", result)
        _, data = self.feed.posts[-1]
        self.assertNotIn("includeQueryFeatures", data)
        self.assertNotIn("not-a-provider-field", json.dumps(data))
        self.assertEqual(data["items"][0]["extended"]["mods"]["explicit"][0]["magnitudes"][0]["value"], 82)
        self.assertIn('invalid_filters', self.query(search("copied_item:" + json.dumps(ITEM) + " " + MARKET)))
        self.assertEqual(len(self.feed.posts), 1)

    def test_equivalent_stat_matches_are_one_estimate_feature(self):
        text = ("Item Class: Body Armours\nRarity: Rare\nSorrow Shroud\nRuneforged Explorer Armour\n"
                "--------\nRunic Ward: 89 (augmented)\n--------\nItem Level: 38\n--------\n"
                '{ Prefix Modifier "Flexible" (Tier: 6) }\n+59(47-71) to Armour')
        combined = "explicit.stat_3484657501,explicit.stat_809229260"
        result = self.query("estimate {details:true text:" + json.dumps(text) + "}")
        self.assertIn('value: 8', result)
        self.assertIn('suggested: "' + combined + '"', result)
        item = self.feed.posts[-1][1]["items"][0]
        self.assertEqual(item["extended"]["hashes"]["explicit"], [[combined, [0]]])
        self.assertEqual(item["extended"]["mods"]["explicit"][0]["magnitudes"], [dict(hash=combined, value=59)])
        self.assertIn(dict(displayMode=0, type=54, values=[["89", 1]]), item["properties"])

    def test_estimate_preserves_partial_stats_and_correlates_display_lines_to_actual_affixes(self):
        raw = ITEM.replace("+82(70-89) to maximum Life", 'New effect at 20(10-25)%\n'
                          '{ Prefix Modifier "Healthy" }\n+82(70-89) to maximum Life\n'
                          '{ Prefix Modifier "Flexible" }\n+19 to Spirit\n+13 to maximum Life')
        result = self.query("estimate {details:true text:" + json.dumps(raw) + "}")
        self.assertIn('value: 8', result)
        self.assertEqual(result.count('suggested: "explicit.life"'), 1)
        item = self.feed.posts[-1][1]["items"][0]
        self.assertNotIn("not-a-provider-field", json.dumps(item))
        self.assertEqual(item["explicitMods"], ["New effect at 20%", "+95 to maximum Life", "+19 to Spirit"])
        self.assertEqual(item["extended"]["hashes"]["explicit"], [["explicit.life", [0, 1]], ["explicit.spirit", [1]]])
        self.assertEqual(item["extended"]["mods"]["explicit"], [
            dict(magnitudes=[dict(hash="explicit.life", value=82)]),
            dict(magnitudes=[dict(hash="explicit.spirit", value=19), dict(hash="explicit.life", value=13)])])
        only_unknown = ITEM.replace("+82(70-89) to maximum Life", "New affix")
        result = self.query("estimate {text:" + json.dumps(only_unknown) + "}")
        self.assertIn('value: 8', result)
        item = self.feed.posts[-1][1]["items"][0]
        self.assertEqual(item["explicitMods"], ["New affix"])
        self.assertEqual(item["extended"]["hashes"]["explicit"], [])
        self.assertEqual(item["extended"]["mods"]["explicit"], [])
        for bad in (ITEM.replace("+82", "+1000000001"), ITEM + "\n--------\nUnidentified",
                    only_unknown.replace('{ Prefix Modifier "Healthy" (Tier: 2) \u2014 Life }\n', '')):
            self.assertIn('ineligible', self.query("estimate {text:" + json.dumps(bad) + "}"))
        self.assertEqual(len(self.feed.posts), 2)

    def test_exact_mod_types_need_two_corresponding_filters_and_no_other_owner(self):
        item = ITEM.replace("Prefix Modifier", "Desecrated Prefix Modifier").replace("maximum Life", "Spirit")
        result = self.query("inspect {evaluate:true text:" + json.dumps(item) + "}")
        self.assertIn('id: "desecrated.spirit"', result)
        self.assertIn('explicit_id: "explicit.spirit"', result)
        self.assertNotIn("82(70-89)", result)
        for key in ("explicit.spirit", "desecrated.spirit"):
            draft = 'copied_item:' + json.dumps(item) + ' groups {mode:"and" filters {id:"' + key + '" bounds {min:82}}}'
            self.assertIn("search_id:", self.query(search(draft)))
            self.assertEqual(self.feed.posts[-1][1]["query"]["stats"][0]["filters"][0]["id"], key)
        other = item.replace("Spirit", "Dexterity")
        self.assertNotIn("explicit_id:", self.query("inspect {evaluate:true text:" + json.dumps(other) + "}"))
        self.assertIn("invalid_filters", self.query(search('copied_item:' + json.dumps(other) +
            ' groups {mode:"and" filters {id:"explicit.life"}}')))
        duplicate = item.replace("--------\nNote:", '{ Prefix Modifier "Other" }\n+15 to Spirit\n--------\nNote:')
        self.assertNotIn("explicit_id:", self.query("inspect {evaluate:true text:" + json.dumps(duplicate) + "}"))

    def test_gear_display_and_filters_follow_original_quality_projection(self):
        fixtures = Path(__file__).parents[1] / "fixtures"
        for case in json.loads((fixtures / "poe2_trade_properties.json").read_text()):
            with self.subTest(case=case["name"]):
                armour = case["category"] == "armour.chest"
                kind, base = ("Body Armours", "Runeforged Explorer Armour") if armour else ("Bows", "Short Bow")
                text = [f'Item Class: {kind}', 'Rarity: ' + case["rarity"], "Dusk Flight", base, "--------"]
                text.extend(p["name"] + ": " + ", ".join(p["values"]) for p in case["properties"])
                text.extend(["--------", "Item Level: 80"])
                if case.get("corrupted"):
                    text.extend(["--------", "Corrupted"])
                result = self.query("inspect {evaluate:true text:" + json.dumps("\n".join(text)) + "}")
                visible = re.findall(r'properties \{\s*text: "([^"]+)"', result)
                expected = case["expected"]["properties"]
                self.assertEqual(visible, [p["name"] + ": " + p["value"] for p in expected])
                for line, prop in zip(visible, expected):
                    stat = next((row for row in result.split("modifiers {")[1:]
                                 if f'text: "{line}"' in row.split("properties {")[0]), None)
                    if prop["min"] is None:
                        self.assertIsNone(stat)
                        continue
                    self.assertIsNotNone(stat)
                    stat = stat.split("properties {")[0]
                    self.assertRegex(stat, r'all_mods \{\s*min: ' + re.escape(str(prop["min"])) + r'\s')
                    self.assertRegex(stat, r'fuzzy \{\s*min: ' + re.escape(str(prop["broad_min"])) + r'\s')
                    self.assertNotIn("selected: true", stat)

    def test_weapon_inspect_prediction_and_listing_use_actual_damage(self):
        weapon = (Path(__file__).parents[1] / "fixtures" / "poe2_property_weapon.txt").read_text()
        def inspect(text, evaluate=True):
            return self.query("inspect {evaluate:" + json.dumps(evaluate) + " text:" + json.dumps(text) + "}")
        result = inspect(weapon, False)
        for line in ("DPS: 300", "Physical DPS: 225", "Physical Damage: 100-200", "Elemental DPS: 75"):
            self.assertIn(f'text: "{line}"', result)
        self.assertIn("value: 8", self.query("estimate {text:" + json.dumps(weapon) + "}"))
        props = self.feed.posts[-1][1]["items"][0]["properties"]
        self.assertIn(dict(type=9, displayMode=0, values=[["100-200", 1]]), props)
        self.assertIn(dict(type=10, displayMode=0, values=[["10-20", 0], ["30-40", 0]]), props)
        self.feed.listing_ids = ["modifiable"]
        listing = self.page(self.query(search()))
        self.assertIn('text: "DPS: 30"', listing)
        self.assertNotIn("Physical Damage:", listing)
        for status in ("Corrupted", "Mirrored", "Sanctified", "Unmodifiable"):
            self.assertIn('text: "DPS: 300"', inspect(weapon + "\n--------\n" + status))
        for damage in ("100-200, ??", "200-100", "100-200\nPhysical Damage: 100-200"):
            malformed = inspect(weapon.replace("100-200", damage))
            self.assertNotIn('"property.dps"', malformed)
            self.assertIn("Physical Damage:", malformed)
        for quality in ("??", "+10%\nQuality: +5%"):
            incomplete = inspect(weapon.replace("+10%", quality))
            self.assertNotIn('"property.quality"', incomplete)
            self.assertIn('text: "DPS: 300"', incomplete)

    def test_equipment_and_gem_properties_follow_copied_item_data(self):
        def inspect(name):
            item = (Path(__file__).parents[1] / "fixtures" / ("poe2_" + name + ".txt")).read_text()
            return self.query("inspect {evaluate:true text:" + json.dumps(item) + "}")

        gem = inspect("tame_beast")
        for value in ['"property.gem_sockets"', '"Sockets: 2"', '"property.gem_level"', '"Level: 13"', '"92 Dex"']:
            self.assertIn(value, gem)
        self.assertIn("automatic: true", gem)
        for key in ("gem_sockets", "gem_level"):
            row = gem.split(f'id: "property.{key}"')[1].split("modifiers {")[0]
            self.assertIn("selected: true", row)
        source = (Path(__file__).parents[1] / "fixtures" / "poe2_tame_beast.txt").read_text()
        draft = ('copied_item:' + json.dumps(source) + ' groups { mode:"and"'
                 ' filters {id:"property.gem_level" bounds {min:13}}'
                 ' filters {id:"property.gem_sockets" bounds {min:2 max:2}} }')
        self.assertIn('search_id:', self.query(search(draft)))
        filters = self.feed.posts[-1][1]["query"]["filters"]["misc_filters"]["filters"]
        self.assertEqual(filters["gem_level"], {"min": 13})
        self.assertEqual(filters["gem_sockets"], {"min": 2, "max": 2})
        unique = inspect("unique_spear")
        for value in [r'"Tyranny\'s Grip"', '"Level: 55"', '"31 Str"', '"76 Dex"']:
            self.assertIn(value, unique)

    def test_estimate_details_include_only_editable_unique_rows(self):
        result = self.query("estimate { details:true text:" + json.dumps(ITEM) + "}")
        self.assertTrue(self.feed.posts[-1][1]["includeQueryFeatures"])
        self.assertEqual(result.count('suggested: "explicit.life"'), 1)
        self.assertNotIn("lowering:", result)

    def test_profile_category_and_extra_exact_offer_are_independent(self):
        for kind, rarity, flag, category, exact in [
                ("Body Armours", "Rare", "", "nonunique", True),
                ("Rings", "Magic", "", "nonunique", False),
                ("Rings", "Rare", "Fractured Item", "base", True),
                ("Rings", "Rare", "Corrupted", "nonunique", True),
                ("Bows", "Rare", "Twice Corrupted", "nonunique", True),
                ("Rings", "Rare", "Mirrored", "unmodifiable", True),
                ("Jewels", "Magic", "", "nonunique", True),
                ("Tablets", "Magic", "", "nonunique", True),
                ("Waystones", "Rare", "Corrupted", "nonunique", False),
                ("Life Flasks", "Rare", "", "relic-flask", False),
                ("Rings", "Unique", "Corrupted", "unique", False)]:
            with self.subTest(kind=kind, rarity=rarity, flag=flag):
                text = f"Item Class: {kind}\nRarity: {rarity}\nGold Ring\n--------\nItem Level: 80"
                if flag:
                    text += "\n--------\n" + flag
                reply = self.query("inspect {evaluate:true text:" + json.dumps(text) + "}")
                self.assertIn(f'profile: "{category}"', reply)
                self.assertEqual("offer_exact: true" in reply, exact)

    def test_quick_price_budgets_unique_filter_ids_and_broad_retains_the_full_order(self):
        def ranks(kind, base, flag=""):
            text = (f"Item Class: {kind}\nRarity: Rare\n{base}\n--------\nItem Level: 80\n--------\n"
                    '{ Prefix Modifier "One" \u2014 Life }\n+82 to maximum Life\n+12 to Spirit\n'
                    '{ Prefix Modifier "Two" \u2014 Life }\n+11 to Spirit\n'
                    '{ Suffix Modifier "Three" \u2014 Life }\nGain 12 Life every 5 seconds\n'
                    '{ Prefix Modifier "Four" \u2014 Life }\n10% increased Movement Speed\n')
            if flag:
                text += "--------\n" + flag
            reply = self.query("inspect {evaluate:true wait_for_details:true text:" + json.dumps(text) + "}")
            found = {}
            for row in reply.split("modifiers {")[1:]:
                key = re.search(r'id: "explicit\.(\w+)"', row)
                if key:
                    rank = re.search(r'broad_rank: (\d+)', row)
                    self.assertIsNotNone(rank, row)
                    found[key[1]] = (int(rank[1]), "selected: true" in row)
            self.assertEqual(sorted(n for n, _ in found.values()), [1, 2, 3, 4])
            return [key for key, (_, selected) in found.items() if selected]

        self.assertEqual(ranks("Rings", "Gold Ring"), ["life", "spirit", "rate", "movement"])
        self.assertEqual(ranks("Rings", "Gold Ring", "Corrupted"), ["life", "spirit", "rate"])
        self.assertEqual(ranks("Tablets", "Tablet"), ["life", "rate"])
        self.assertEqual(len(ranks("Jewels", "Ruby")), 3)
        self.assertEqual(len(ranks("Jewels", "Emerald")), 2)

    def test_unrevealed_slots_have_their_own_occupancy_and_searchable_alternatives(self):
        self.feed.pseudo = [dict(id=f"pseudo.pseudo_number_of_{key}_mods", text=f"# {key} Modifiers")
                            for key in ("unrevealed_prefix", "unrevealed_suffix", "unrevealed",
                                        "empty_prefix", "empty_suffix")]
        raw = ITEM.split("\n--------\nNote:")[0] + "\nDesecrated Suffix (desecrated)\n--------\nDesecrated Prefix"
        def inspect(evaluate):
            return self.query("inspect {evaluate:" + json.dumps(evaluate) + " text:" + json.dumps(raw) + "}")
        checked = inspect(False)
        self.assertNotIn("pseudo_number_of_", checked)
        self.assertEqual(checked.count('resolution: "unrevealed"'), 2)
        for row in checked.split("modifiers {")[1:]:
            if 'resolution: "unrevealed"' in row:
                self.assertNotIn("tier:", row)
                self.assertNotIn("Healthy", row)
        reply = inspect(True)
        def count(key):
            return reply.split(f'id: "pseudo.pseudo_number_of_{key}_mods"')[1].split("modifiers {")[0]
        for side in ("prefix", "suffix"):
            row = count("unrevealed_" + side)
            self.assertIn("value: 1", row)
            self.assertIn('merged_into: "pseudo.pseudo_number_of_unrevealed_mods"', row)
            self.assertNotIn("exact: true", row)
        self.assertIn("value: 2", count("unrevealed"))
        self.assertIn("exact: true", count("unrevealed"))
        self.assertIn("value: 1", count("empty_prefix"))
        self.assertIn("value: 2", count("empty_suffix"))

    def test_unsupported_unrevealed_slots_remain_visible(self):
        self.feed.pseudo = [dict(id="pseudo.pseudo_number_of_unrevealed_suffix_mods",
                                 text="# Unrevealed Suffix Modifiers")]
        raw = ITEM.split("\n--------\nNote:")[0] + "\n--------\nDesecrated Prefix\nDesecrated Suffix"
        reply = self.query("inspect {evaluate:true text:" + json.dumps(raw) + "}")
        prefix = reply.split('text: "Desecrated Prefix"')[1].split("modifiers {")[0]
        self.assertNotIn("merged_into:", prefix)
        self.assertIn('merged_into: "pseudo.pseudo_number_of_unrevealed_suffix_mods"', reply)
        self.assertIn("1 Unrevealed Suffix Modifier", reply)

    def test_custom_profiles_do_not_replace_the_builtin_ranges(self):
        prefix = "inspect {evaluate:true text:" + json.dumps(ITEM)
        recipe = ' recipes {id:3 lower:-20 upper:5 sections:"explicit"}'
        for invalid in (recipe * 2, recipe.replace("explicit", "unknown"), recipe.replace("-20", "6")):
            self.assertIn("INVALID", self.query(prefix + invalid + "}"))
        self.assertFalse(self.feed.gets)
        reply = self.query(prefix + recipe + " recipes {id:4 lower:-50 upper:50}}")
        self.assertRegex(reply, r"fuzzy \{\s+min: 74\s+\}")
        self.assertRegex(reply, r"all_mods \{\s+min: 82\s+\}")
        self.assertRegex(reply, r"presets \{\s+id: 3\s+enabled: true\s+bounds \{\s+min: 66\s+max: 86")
        self.assertRegex(reply, r"presets \{\s+id: 4\s+bounds \{\s*\}")
        self.assertFalse(self.feed.posts)

    def test_cold_ranking_is_optional_shared_and_cached_on_disk(self):
        self.feed.release.clear()
        text = json.dumps(ITEM.replace("82(70-89)", "89(70-89)"))
        lookup = "inspect {evaluate:true text:" + text + "}"
        follow = "inspect {evaluate:true wait_for_details:true text:" + text + "}"
        try:
            first = self.query(lookup)
            self.assertIn('ranking: "loading"', first)
            self.assertIn('id: "explicit.life"', first)
            self.assertTrue(self.feed.enriching.wait(2))
            menu = self.query('catalog {section:"currencies"}')
            self.assertIn("Divine Orb", menu)
            self.assertIn("/api/trade2/data/static", self.feed.gets)
        finally:
            self.feed.release.set()
        for attempt in range(2):
            if attempt:
                self.stop()
                self.start()
            result = self.query(follow)
            self.assertIn('ranking: "ready"', result)
            self.assertIn('tiers: 10', result)
            self.assertIn('score: 5.05', result)
            self.assertIn('sources: "base_maximum_life"', result)
        self.assertEqual(sum(p.startswith("/poe2/") for p in self.feed.gets), 3)

    def test_only_unresolved_unique_items_offer_distinct_catalog_choices(self):
        raw = "Item Class: Rings\nRarity: Unique\nPearl Ring\n--------\nItem Level: 82\n--------\nUnidentified"
        known = raw.replace("Pearl Ring", "North\nPearl Ring").split("\nUnidentified")[0]
        def inspect(text):
            return self.query("inspect {evaluate:true text:" + json.dumps(text) + "}")
        ordinary = inspect(known)
        self.assertNotIn("variants:", ordinary)
        self.assertIn('conditions: "Not Cultivated Vaal Unique"', ordinary)
        for special in ("+40 to Spirit (mutated)", "{ Vaal Unique Modifier }\n+40 to Spirit"):
            cultivated = inspect(known + "\n" + special)
            self.assertIn('conditions: "Cultivated Vaal Unique"', cultivated)
            self.assertNotIn('conditions: "Not Cultivated Vaal Unique"', cultivated)
            self.assertIn('section: "mutated"', cultivated)
        single = inspect(raw.replace("Pearl Ring", "Gold Ring"))
        self.assertIn('name: "Spark"', single)
        self.assertNotIn("variants:", single)
        unknown = inspect(raw)
        self.assertNotIn("automatic: true", unknown)
        self.assertEqual(unknown.count("variants:"), 2)
        for candidate in ("North", "South"):
            self.assertIn(f'variants: "{candidate}"', unknown)
        draft = ('copied_item:' + json.dumps(raw) + ' conditions:"Unidentified" conditions:"Modifiable"'
                 ' conditions:"Not Cultivated Vaal Unique" level {min:82}')
        for bad in (draft, draft + ' name:"Spark"', 'copied_item:' + json.dumps(known) + ' name:"South"',
                    draft + ' name:"South" conditions:"Cultivated Vaal Unique"',
                    draft + ' name:"South" conditions:"Identified"',
                    'copied_item:' + json.dumps(ITEM) + ' conditions:"Not Cultivated Vaal Unique"'):
            self.assertIn("invalid_filters", self.query(search(bad)))
        self.assertFalse(self.feed.posts)
        self.assertIn("search_id:", self.query(search(draft + ' name:"South"')))
        query = self.feed.posts[-1][1]["query"]
        self.assertEqual((query["name"], query["type"]), ("South", "Pearl Ring"))
        self.assertEqual(query["filters"]["misc_filters"]["filters"]["identified"]["option"], "false")
        self.assertEqual(query["filters"]["misc_filters"]["filters"]["mutated"]["option"], "false")
        self.assertEqual(query["filters"]["type_filters"]["filters"]["ilvl"], {"min": 82})
        self.assertNotIn("ilvl", query["filters"]["misc_filters"]["filters"])
        opposite = draft.replace('conditions:"Unidentified"', 'conditions:"Identified"').replace(
            'conditions:"Not Cultivated', 'conditions:"Cultivated')
        self.assertIn("search_id:", self.query(search(opposite + ' name:"South"')))
        flags = self.feed.posts[-1][1]["query"]["filters"]["misc_filters"]["filters"]
        self.assertEqual(flags["identified"]["option"], "true")
        self.assertEqual(flags["mutated"]["option"], "true")

    def test_cultivated_unique_prediction_preserves_the_changed_modifier(self):
        raw = ("Item Class: Rings\nRarity: Unique\nSpark\nGold Ring\n--------\nItem Level: 82\n"
               "--------\n{ Vaal Unique Modifier }\n+40 to Spirit\n--------\nNote: not-a-provider-field")
        estimate = self.query("estimate {text:" + json.dumps(raw) + "}")
        self.assertIn("value: 8", estimate)
        item = self.feed.posts[-1][1]["items"][0]
        self.assertTrue(item["mutated"])
        self.assertEqual(item["mutatedMods"], ["+40 to Spirit"])
        self.assertNotIn("not-a-provider-field", str(item))

    def test_warning_needs_matching_domain_and_comparable_roll(self):
        item = ('Item Class: Waystones\nRarity: Magic\nWaystone\n--------\n'
                'Revives Available: 2 (augmented)\nPack Size: +34% (augmented)\n--------\n'
                '{ Prefix Modifier "Danger" }\nMonsters have 20(15-30)% increased Life')
        result = self.query("inspect {wait_for_details:true text:" + json.dumps(item) + "}")
        self.assertEqual(result.count("properties {"), 2)
        self.assertEqual(result.count("modifiers {"), 1)
        self.assertIn('text: "Pack Size: +34%"', result)
        self.assertIn('warning: "MapFamily"', result)
        self.assertIn("warning_roll: 20", result)
        self.assertNotIn("MonsterFamily", result)
        result = self.query("inspect {text:" + json.dumps(item + "\nGain 10 Mana") + "}")
        self.assertNotIn("warning_roll:", result)
        self.assertEqual(result.count('warning: "MapFamily"'), 2)
        self.assertFalse(any("/trade2/" in path for path in self.feed.gets))

    def test_table_data_retains_provider_types_and_omits_incomplete_stat_actions(self):
        self.feed.listing_ids = ["gem", "weapon"]
        rows = self.page(self.query(search()))
        for field in ('method: "whisper"', 'method: "secure"', "indexed_ms: 1767225600000",
                      "gem_level: 17", "required_level: 72", "sockets: 2", "quality: 15", "dps: 30"):
            self.assertIn(field, rows)
        self.assertEqual(rows.count("indexed_ms:"), 1)
        self.assertEqual(rows.count('stat_ids: "explicit.life"'), 1)
        self.assertIn('base: "Long Bow"', rows)
        self.assertIn('text: "Level: 65"', rows)
        self.assertIn('text: "72 Dex"', rows)
        self.assertIn('text: "Physical DPS: 30"', rows)
        self.assertNotIn("Physical Damage:", rows)
        self.assertIn('conditions: "Corrupted"', rows)
        self.assertIn('conditions: "Cultivated Vaal Unique"', rows)
        gem, weapon = rows.split('id: "weapon"', 1)
        self.assertIn('text: "Sockets: 2"', gem)
        self.assertIn('conditions: "Modifiable"', gem)
        self.assertNotIn('conditions: "Modifiable"', weapon)
        self.assertNotIn('Skill Gems', rows)

    def test_page_order_refresh_and_league_scope(self):
        first = self.query(search())
        rows = self.page(first)
        self.assertLess(rows.index('id: "a"'), rows.index('id: "b"'))
        self.assertNotIn("gone", rows)
        self.assertIn('revision: 4', self.query(search(), 4))
        self.assertEqual(len(self.feed.posts), 1)
        new = self.page(self.query(search(BASE + " descending:true")))
        self.assertLess(new.index('id: "b"'), new.index('id: "a"'))
        self.page(self.query(search(BASE.replace("Standard", "Test"))))
        self.page(self.query(search(BASE, "refresh:true")))
        fetches = [url.split("/")[-1].split("?")[0] for url in self.feed.gets if "/fetch/" in url]
        self.assertEqual(fetches, ["a,gone,b", "gone", "a,gone,b", "a,gone,b"])
        self.assertIn("search_expired", self.query("page {handle:1}"))

    def test_automatic_budget_and_coalescing(self):
        self.feed.quota = True
        self.feed.resume.clear()
        first = self.connect()
        first.sendall(message(search()))
        self.assertTrue(self.feed.entered.wait(3))
        second = self.connect()
        second.sendall(message(search(), 2))
        self.feed.resume.set()
        a, b = n.receive(first), n.receive(second)
        self.assertIn("usage: 0.75", a)
        self.assertIn("revision: 1", a)
        self.assertIn("revision: 2", b)
        self.assertEqual(handle(a), handle(b))
        cached = self.query(search(), 3)
        self.assertEqual(handle(b), handle(cached))

        def stamp(record):
            return int(re.search(r"budget_observed_ns: (\d+)", record)[1])

        self.assertGreater(stamp(cached), max(stamp(a), stamp(b)))
        self.assertIn("usage: 0.75", cached)
        self.assertEqual(len(self.feed.posts), 1)
        other = BASE + ' sort:"ilvl"'
        self.assertIn("manual_search_required", self.query(search(other, "automatic:true")))
        self.assertEqual(len(self.feed.posts), 1)
        self.assertIn("search_id", self.query(search(other)))
        self.assertEqual(len(self.feed.posts), 2)

    def test_search_publication_survives_original_reader_disconnect(self):
        self.feed.resume.clear()
        with self.connect() as first:
            first.sendall(message(search()))
            self.assertTrue(self.feed.entered.wait(3))
        with self.connect() as second:
            second.sendall(message(search(), 2))
            self.feed.resume.set()
            result = n.receive(second)
        self.assertIn("revision: 2", result)
        self.assertEqual(handle(result), handle(self.query(search(), 3)))
        self.assertEqual(len(self.feed.posts), 1)

    def test_failed_read_is_not_cached_as_empty(self):
        self.feed.fail = 500
        self.assertIn("provider_unavailable", self.query(search()))
        self.feed.fail = 0
        self.assertIn("search_id", self.query(search()))
        self.feed.fail = 429
        limited = self.query(search(BASE, "refresh:true"))
        self.assertIn("rate_limited", limited)
        self.assertRegex(limited, "retry_ms: 2[45]")
        self.assertFalse(self.trade_failures())
        self.assertIn("search_id", self.query(search()))
        self.assertEqual(len(self.feed.posts), 3)

    def test_link_roundtrip_numeric_and_string_ids(self):
        for key in ("n:7", "s:7"):
            draft = BASE + " " + MARKET.replace("n:7", key)
            result = self.query("link {draft {" + draft + "}}")
            url = re.search(r'url: "([^"]+)"', result)[1]
            restored = self.query('link {url:"' + url + '"}')
            self.assertIn(f'option: "{key}"', restored)
            self.assertIn("invalid_link", self.query('link {url:"' + url.replace("pathofexile2.com", "example.org") + '"}'))
        self.assertFalse(self.feed.posts)
        self.assertTrue(all("/data/" in path for path in self.feed.gets))

    def test_link_preserves_filter_groups_disabled_rows_and_options(self):
        draft = (BASE + ' groups {mode:"count" count {min:1} '
                 'filters {id:"explicit.life" bounds {min:15}} '
                 'filters {id:"explicit.spirit" disabled:true bounds {max:35}}} ' + MARKET)
        encoded = self.query("link {draft {" + draft + "}}")
        url = re.search(r'url: "([^"]+)"', encoded)[1]
        restored = self.query('link {url:"' + url + '"}')
        self.assertEqual(restored.count("groups {"), 2)
        for part in ('mode: "count"', 'count {', 'min: 1\n', 'id: "explicit.life"', 'min: 15',
                     'id: "explicit.spirit"', 'disabled: true', 'max: 35', 'option: "n:7"'):
            self.assertIn(part, restored)
        self.assertFalse(self.feed.posts)

    def test_exchange_favorite_preserves_display_order_and_requested_stock(self):
        export = ('export_tree {entries {name:"Orbs" draft {have:"exalted" want:"divine" '
                  'stock {min:5 max:8} sort:"stock" descending:true}}}')
        reply = self.query(export)
        token = re.search(r'share_code: "([^"]+)"', reply)[1]
        restored = self.query('import_code:"' + token + '"')
        for part in ('sort: "stock"', 'descending: true', 'stock {', 'min: 5', 'max: 8'):
            self.assertIn(part, restored)
        self.assertFalse(self.feed.posts)

    def test_exchange_and_currency_history(self):
        item = "Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 5/10"
        result = self.query("inspect {evaluate:true text:" + json.dumps(item) + "}")
        self.assertIn('id: "property.stock"', result)
        self.assertIn('value: 5', result)
        edited = 'copied_item:' + json.dumps(item) + ' currency:"exalted" status:"online" stock {min:3}'
        self.assertIn('lot: 2', self.query(search(edited)))
        self.assertEqual(self.feed.posts[-1][1]["query"]["stock"], {"min": 3})
        found = self.query(search('have:"exalted" want:"divine" status:"online" stock {min:2}'))
        self.assertIn("amount: 40", found)
        self.assertIn("lot: 2", found)
        self.assertIn("stock: 5", found)
        result = self.query('prices {league:"Standard" quote:"exalted" instruments:"divine"}')
        self.assertIn('value: 91', result)
        self.assertLess(result.index('history: 90'), result.index('history: 91'))
        self.assertIn('different_league', self.query('prices {league:"Test" instruments:"divine"}'))
        self.assertIn("INVALID", self.query(search('have:"exalted"')))

    def test_exchange_groups_whole_lots_in_provider_order_and_reuses_display_sorts(self):
        def offer(currency, amount, lot=1, stock=11):
            return dict(exchange=dict(currency="exalted", amount=amount, whisper="{0} Exalted"),
                        item=dict(currency=currency, amount=lot, stock=stock, whisper="{0} " + currency))

        def seller(name, *offers):
            return dict(id=name, listing=dict(account=dict(name=name), whisper="@" + name + " {0} for {1}",
                                              offers=offers))

        self.feed.sellers = {"A": seller("A", offer("divine", 90, 2), offer("chaos", 3),
                                         offer("annul", 4), offer("divine", 1, 9, 8)),
                             "B": seller("B", offer("divine", 100, 4))}
        draft = 'have:"exalted" want:"divine" want:"chaos" status:"online"'
        first = self.query(search(draft + ' sort:"stock" descending:true'))
        self.assertEqual(first.count("listings {"), 2)
        self.assertEqual(first.count("offers {"), 3)
        self.assertLess(first.index('amount: 90'), first.index('amount: 3'))
        self.assertLess(first.index('amount: 3'), first.index('account: "B"'))
        self.assertIn('receive_text: "{0} chaos"', first)
        self.assertNotIn("annul", first)
        self.assertNotIn("sort", self.feed.posts[-1][1])
        second = self.query(search(draft + ' sort:"price"'))
        self.assertEqual(handle(first), handle(second))
        self.assertEqual(len(self.feed.posts), 1)

    def test_exchange_does_not_truncate_a_seller_after_fifty_offers(self):
        offer = dict(exchange=dict(currency="exalted", amount=3), item=dict(currency="chaos", amount=1, stock=7))
        self.feed.sellers = {"A": dict(id="A", listing=dict(account=dict(name="A"), offers=[offer] * 52))}
        result = self.query(search('have:"exalted" want:"chaos"'))
        self.assertEqual(result.count("listings {"), 1)
        self.assertEqual(result.count("offers {"), 52)

    def test_ledger_rates_resolve_labels_prefer_direct_and_do_not_cross_leagues(self):
        request = ('prices {rates:true league:"Standard" quote:"exalted" instruments:"Exalted Orb" '
                   'instruments:"annul" instruments:"Chaos Orb" instruments:"chance-shard" instruments:"missing"}')
        reply = self.query(request)
        self.assertRegex(reply, r'id: "Exalted Orb"\s+factor: 1\s')
        self.assertRegex(reply, r'id: "annul"\s+factor: 182\s')
        self.assertRegex(reply, r'id: "Chaos Orb"\s+factor: 3\s')
        self.assertNotIn("chance-shard", reply)
        self.assertNotIn("missing", reply)
        self.assertNotIn("history:", reply)
        other = self.query(request.replace("Standard", "Test"))
        self.assertIn("different_league", other)
        self.assertNotIn("rates {", other)
        self.assertFalse(self.feed.posts)

    def test_shared_tree_uses_site_shape_and_returns_a_preview(self):
        rows = ('entries {name:"Craft" color:"lavender"} entries {name:"Rings" parent:0} '
                'entries {name:"Gold" parent:1 draft {' + BASE + ' ' + MARKET + ' level {min:64} sort:"ilvl" descending:true}}')
        reply = self.query("export_tree {" + rows + "}")
        token = re.search(r'share_code: "exile-market:1:([^"]+)"', reply)[1]
        source = json.loads(gzip.decompress(base64.b64decode(token, validate=True)))
        item = source["entry"]["children"][0]["favorites"][0]
        self.assertEqual(item["request"]["sort"], {"ilvl": "desc"})
        self.assertEqual(item["request"]["query"]["filters"]["type_filters"]["filters"]["ilvl"], {"min": 64})
        self.assertEqual(item["request"]["query"]["stats"][0]["filters"][0]["value"], {"option": 7})
        self.assertNotIn("parent", item)
        self.assertNotIn("Standard", str(source))
        received = self.query('import_code:"exile-market:1:' + token + '"')
        self.assertIn("preview {", received)
        self.assertIn("parent: 0", received)
        self.assertIn("parent: 1", received)
        self.assertIn('option: "n:7"', received)
        self.assertIn("descending: true", received)
        self.assertIn("min: 64", received)
        self.assertFalse(self.feed.posts)
        self.assertEqual({p.split("/")[-1] for p in self.feed.gets}, {"items", "stats", "filters"})

    def test_external_exchange_share_and_limits(self):
        draft = dict(engine="new", query=dict(have=["divine"], want=["exalted"], status=dict(option="online")))
        source = dict(game="poe2", kind="exchange", type="favorite", entry=dict(name="Orbs", request=draft))

        def encode(padding):
            raw = json.dumps(source).encode() + b" " * padding
            return 'import_code:"exile-market:1:' + base64.b64encode(gzip.compress(raw, 0 if padding < 100000 else 9)).decode() + '"'

        request = encode(66000)
        self.assertGreater(len(message(request)), 65536)
        self.assertIn('want: "exalted"', self.query(request))
        self.assertIn("invalid_share", self.query(encode(262144)))
        self.assertIn("INVALID", self.query('catalog {section:"' + "x" * 65536 + '"}'))
        draft["untrusted"] = True
        self.assertIn("invalid_share", self.query(encode(0)))
        self.assertFalse(self.feed.posts)

    def test_no_partial_shared_tree(self):
        prefix = 'export_tree {entries {name:"Craft"} '
        for row in ('name:"Cycle" parent:1', 'name:"Other"', 'name:"Bad" parent:0 color:"red"',
                    'name:"Private" parent:0 draft {copied_item:"private"}',
                    'name:"One" parent:0 draft {base:"Gold Ring"}} entries {name:"Two" parent:0 draft {have:"divine" want:"exalted"}'):
            self.assertIn("invalid_share", self.query(prefix + "entries {" + row + "}}"))
        self.assertFalse(self.feed.gets)
        unknown = 'entries {name:"Missing" parent:0 draft {base:"Missing"}}'
        self.assertIn("invalid_filters", self.query(prefix + unknown + "}"))
        self.assertFalse(self.feed.posts)

    def test_restore_is_local_even_on_a_cold_or_incomplete_comparison(self):
        draft = 'league:"Standard" copied_item:' + json.dumps(ITEM)
        pseudo = ' groups {mode:"and" filters {id:"pseudo.missing"}}'

        def miss(fields):
            before = (len(self.feed.posts), len(self.feed.gets))
            reply = self.query("restore {" + fields + "}", 28)
            self.assertIn("revision: 28", reply)
            self.assertNotIn("status:", reply)
            self.assertNotIn("handle:", reply)
            self.assertEqual((len(self.feed.posts), len(self.feed.gets)), before)

        miss(draft + pseudo)
        self.assertEqual(self.feed.gets, [])
        first = self.query(search(draft))
        self.assertIn("handle:", first)
        miss(draft)
        self.page(first)
        miss(draft.replace("Standard", "Test"))
        miss(draft + " descending:true")
        miss(draft + pseudo)
        self.assertNotIn("service.trade.evaluate_filters", self.trade_failures())
        self.assertIn("invalid_filters", self.query(search(draft + " " + MARKET)))
        self.assertIn("service.trade.evaluate_filters", self.trade_failures())
        before = (len(self.feed.posts), len(self.feed.gets))
        hit = self.query("restore {" + draft + "}", 29)
        self.assertEqual(handle(hit), handle(first))
        self.assertIn("revision: 29", hit)
        self.assertLess(hit.index('id: "a"'), hit.index('id: "b"'))
        self.assertNotIn("gone", hit)
        self.assertNotIn("next:", hit)
        self.assertEqual((len(self.feed.posts), len(self.feed.gets)), before)
        self.assertIn("service.trade.evaluate_filters", self.trade_failures())
        replacement = self.query(search(draft, "refresh:true"))
        self.assertNotEqual(handle(first), handle(replacement))
        miss(draft)
        self.feed.malformed_page = True
        self.assertIn("invalid_response", self.page(replacement))
        miss(draft)

    def test_restore_uses_the_completed_prefix_and_preserves_the_provider_offset(self):
        draft = 'league:"Standard" copied_item:' + json.dumps(ITEM)
        self.feed.listing_ids = ["a", "gone"] + ["row" + str(i) for i in range(48)]
        first = self.query(search(draft))
        self.page(first)
        restore = "restore {" + draft + "}"
        hit = self.query(restore)
        self.assertEqual(hit.count("listings {"), 9)
        self.assertIn("next: 10", hit)
        for offset in range(10, 50, 10):
            self.query(f"page {{handle:{handle(first)} offset:{offset}}}")
        before = (len(self.feed.posts), len(self.feed.gets))
        hit = self.query(restore)
        self.assertEqual(hit.count("listings {"), 49)
        self.assertLess(hit.index('id: "a"'), hit.index('id: "row47"'))
        self.assertNotIn("next:", hit)
        self.assertEqual((len(self.feed.posts), len(self.feed.gets)), before)

    def test_shared_exchange_does_not_share_incident_ownership(self):
        item = "Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 5/10"
        evaluate = 'copied_item:' + json.dumps(item) + ' currency:"exalted"'
        market = 'have:"exalted" want:"divine"'
        self.feed.sellers = []
        self.assertIn("invalid_response", self.query(search(evaluate)))
        self.feed.sellers = None
        other = self.query(search(market))
        cached = self.query(search(evaluate))
        self.assertEqual(len(self.feed.posts), 2)
        self.assertNotEqual(handle(cached), handle(other))
        self.assertEqual(handle(cached), handle(self.query(search(evaluate))))
        self.assertEqual(set(self.trade_failures()), {"service.trade.evaluate.exchange"})
        self.assertIn("lot: 2", self.query(search(evaluate, "refresh:true")))
        self.assertFalse(self.trade_failures())

    def test_listing_failure_counts_requests_not_readers(self):
        result = self.query(search())
        request = "page {handle:" + str(handle(result)) + "}"
        self.feed.page_error = 502
        a, b = message(request), message(request, 2)
        with self.connect() as first, self.connect() as second:
            first.sendall(a)
            second.sendall(b)
            self.assertIn("provider_unavailable", n.receive(first))
            self.assertIn("provider_unavailable", n.receive(second))
        self.assertIn("provider_unavailable", self.page(result))
        [incident] = self.history("service.trade.market.fetch")
        attempts = sum(path.startswith("/api/trade2/fetch/") for path in self.feed.gets)
        self.assertGreaterEqual(attempts, 2)
        self.assertEqual(incident["count"], attempts)

    def test_cached_estimate_does_not_clear_a_later_failure(self):
        basic = "estimate {text:" + json.dumps(ITEM) + "}"
        detailed = "estimate {details:true text:" + json.dumps(ITEM) + "}"
        self.assertIn("value: 8", self.query(basic))
        self.feed.estimate_error = 503
        self.assertIn("provider_unavailable", self.query(detailed))
        self.assertIn("value: 8", self.query(basic))
        self.assertEqual(len(self.feed.posts), 2)
        self.assertIn("HTTP 503", self.trade_failures()["service.trade.estimate"])
        self.feed.estimate_error = 0
        self.assertIn("value: 8", self.query(detailed))
        self.assertFalse(self.trade_failures())


if __name__ == "__main__":
    unittest.main(argv=[__file__])
