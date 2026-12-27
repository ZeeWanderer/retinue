"""Versioned Warframe provider fixture for independent service clients."""
import base64
import copy
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import lzma
import os
import threading
import time
from unittest.mock import patch

PIXEL = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8"
                         "AAwMCAO+a/2UAAAAASUVORK5CYII=")


VERSION = "1.0.0"
ROOT = f"/items@{VERSION}/data/json/"
RELIC_FILE = ROOT + "Relics.json"
METADATA = ["/latest", ROOT + "?meta"]
ITEMS = {
    "Mods.json": [dict(uniqueName="/mod", name="Example Mod", polarity="madurai", baseDrain=6, fusionLimit=5)],
    "Relics.json": [
        dict(uniqueName="/T1", name="Lith A1 Intact", vaulted=True, rewards=[
            dict(chance=50, item=dict(name="Blade", warframeMarket=dict(urlName="blade"))),
            dict(chance=50, item=dict(name="Forma Blueprint"))]),
        dict(uniqueName="/T2", name="Meso A1 Intact", rewards=[dict(chance=100, item=dict(name="Forma Blueprint"))]),
        dict(uniqueName="/T3", name="Lith B2 Radiant", rewards=[dict(chance=100, item=dict(name="Forma Blueprint"))])],
    "Warframes.json": [dict(uniqueName="/item", name="First Prime", category="Warframes", isPrime=True,
                            masterable=True, imageName="item.png", masteryReq=4,
                            components=[dict(uniqueName="/blade", itemCount=2)])],
    "Components.json": [dict(uniqueName="/blade", name="Blade", imageName="part.png", category="Components")],
    **{key + ".json": [] for key in ("Misc", "Resources", "Primary", "Secondary", "Melee", "Archwing",
                                      "Arch-Gun", "Arch-Melee", "Pets", "Sentinels", "SentinelWeapons")},
}


def metadata(items=ITEMS):
    files = []
    for key, value in items.items():
        raw = json.dumps(value).encode()
        digest = base64.b64encode(hashlib.sha256(raw).digest()).decode()
        files.append(dict(path="/data/json/" + key, size=len(raw), integrity="sha256-" + digest))
    return dict(package="@wfcd/items", version=VERSION, prefix="/data/json/", files=files)


class Feed(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.append(self.path)
        kind = ("catalog" if self.path == "/v2/items" else
                "orders" if self.path.startswith("/v2/orders/") else "other")
        self.server.events.append((time.monotonic(), kind, "received"))
        self.respond()
        self.server.events.append((time.monotonic(), kind, "sent"))

    def respond(self):
        if self.path == "/2/pending.png":
            self.server.mod_requested.set()
            self.server.mod_release.wait(6)
        if self.path in self.server.responses:
            status, body = self.server.responses[self.path]
            if not isinstance(body, bytes):
                body = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path == ROOT + "Mods.json":
            self.server.mod_requested.set()
            self.server.mod_release.wait(6)
        if self.path == "/1/items/images/en/part.png":
            value = PIXEL
        elif self.path == "/4/image/bad.png":
            value = b"not an image"
        elif self.path == "/PublicExport/index_en.txt.lzma":
            value = lzma.compress(b"ExportRecipes_en.json!v1\r\n", format=lzma.FORMAT_ALONE)
        elif self.path == "/PublicExport/Manifest/ExportRecipes_en.json!v1":
            value = dict(ExportRecipes=[
                dict(uniqueName="/blade_bp", resultType="/blade", ingredients=[]),
                dict(uniqueName="/item_bp", resultType="/item", ingredients=[dict(ItemType="/blade", ItemCount=2)]),
                dict(uniqueName="/other_bp", resultType="/other", ingredients=[dict(ItemType="/item", ItemCount=1)])])
        elif self.path == "/latest":
            value = dict(name="@wfcd/items", version=VERSION)
        elif self.path == ROOT + "?meta":
            value = metadata(self.server.items)
        elif self.path.startswith(ROOT) and self.path[len(ROOT):] in self.server.items:
            value = self.server.items[self.path[len(ROOT):]]
            if self.path == getattr(self.server, "corrupt", None):
                value = b"x" * len(json.dumps(value).encode())
        elif self.path == "/v2/items":
            def listing(key, path, name, tags=()):
                return dict(slug=key, gameRef=path, ducats=100, tags=tags,
                            i18n=dict(en=dict(name=name, thumb="items/images/en/part.png")))
            value = dict(data=[
                listing("set", "/item", "First Set", ["warframe", "set"]),
                listing("other", "/other", "Other Set", ["set"]),
                listing("main", "/item_bp", "Main Blueprint"),
                listing("blade", "/blade_bp", "Blade Blueprint")])
        elif self.path == "/v2/orders/item/main/top":
            value = dict(data=dict(sell=[]))
        elif self.path == "/v2/orders/item/other/top":
            value = dict(data={})
        elif self.path == "/v2/orders/item/blade/top":
            self.server.quoted.set()
            self.server.release.wait(6)
            value = dict(data=dict(sell=[dict(platinum=27), dict(platinum=18)]))
        else:
            self.send_error(404)
            return
        body = value if isinstance(value, bytes) else json.dumps(value).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except (ConnectionResetError, BrokenPipeError):
            pass


class LocalFeed:
    def overframe(self, definition="/rifle", *, mixed=False):
        def chunk(data):
            literal = json.dumps(data).replace("\\", "\\\\").replace("'", "\\'")
            return f"module.exports=JSON.parse('{literal}')".encode()

        base = "/_next/static/chunks/"
        mod = dict(id=4, name="Serration", data=dict(ArtifactPolarity="AP_ATTACK", BaseDrain="QA_MEDIUM",
                                                    FusionLimit="QA_VERY_HIGH"))
        weapon = dict(id=87, name="Hunter's Rifle", categories=["weapon", "primary"],
                      data=dict(ArtifactSlots=[{}] * 10))
        build = dict(id=30, item=87, item_rank=30, title="Build", score=2, formas=2,
                     author=dict(username="Name"), slots=[
                         dict(slot_id=2, mod=None), dict(slot_id=1, mod=4, rank=2, polarity=1)])
        equipment = {definition: weapon}
        if mixed:
            equipment["/pistol"] = dict(weapon, id=88, name="Pistol", categories=["weapon", "secondary"])
        listing = "/api/v1/builds/?item_id=87&limit=30&offset=0&sort_by=Score&title=a%26b"
        self.feed.responses.update({
            base + "webpack.js": (404, b'<script src="https://static.overframe.gg/_next/static/chunks/webpack-abcd1234.js">'),
            base + "webpack-abcd1234.js": (200, b'{1:"db/items",2:"db/mods",3:"db/rivens"};'
                                                 b'{21:"ccccdddd",1:"abcd0001",2:"abcd0002",3:"abcd0003"}'),
            base + "db/items.abcd0001.js": (200, chunk(equipment)),
            base + "db/mods.abcd0002.js": (200, chunk({"/damage": mod})),
            base + "db/rivens.abcd0003.js": (200, chunk({"/random": dict(id=5, name="Rifle Riven")})),
            listing: (200, dict(count=1, results=[dict(id=30, item_data=dict(id=87), title="Build",
                                                      score=2, formas=2, author=build["author"])])),
            "/api/v1/builds/30/": (200, build),
        })
        return build

    def setUp(self):
        self.feed = feed = ThreadingHTTPServer(("127.0.0.1", 0), Feed)
        feed.requests = []
        feed.events = []
        feed.responses = {}
        feed.items = copy.deepcopy(ITEMS)
        feed.quoted = threading.Event()
        feed.release = threading.Event()
        feed.mod_requested = threading.Event()
        feed.mod_release = threading.Event()
        threading.Thread(target=feed.serve_forever, args=(0.02,), daemon=True).start()
        self.addCleanup(feed.server_close)
        self.addCleanup(feed.shutdown)
        self.addCleanup(feed.release.set)
        self.addCleanup(feed.mod_release.set)
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{feed.server_port}",
                        RETINUE_ASSET_FEED=f"http://127.0.0.1:{feed.server_port}", NO_PROXY="127.0.0.1"):
            super().setUp()
