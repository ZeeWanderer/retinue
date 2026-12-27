"""Independent wire + fake HTTP provider. Never use a real account or service."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import base64
import hashlib
import json
import struct
import os
import re
import socket
import sqlite3
import threading
import time
import unittest
import sys

if __name__ == "__main__":
    # Leave only the daemon, CLI and protoc paths for the shared harness.
    cases = sys.argv[4:]
    del sys.argv[4:]

import notifications as n
from foundry import attach


class Market(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, authorization=None):
        encoded = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(encoded)))
        if authorization:
            self.send_header("Authorization", authorization)
        self.end_headers()
        try:
            self.wfile.write(encoded)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def request_body(self):
        return json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))) or b"{}")

    def presence(self):
        if self.headers.get("Sec-WebSocket-Protocol") != "wfm":
            return self.reply(400, {})
        proof = self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        self.protocol_version = "HTTP/1.1"
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", base64.b64encode(hashlib.sha1(proof.encode()).digest()).decode())
        self.send_header("Sec-WebSocket-Protocol", "wfm")
        self.end_headers()

        def receive():
            code, size = self.rfile.read(2)
            if code != 0x81 or not size & 0x80:
                raise ValueError("Expected masked text")
            size &= 0x7f
            if size == 126:
                size, = struct.unpack("!H", self.rfile.read(2))
            mask = self.rfile.read(4)
            return json.loads(bytes(c ^ mask[i % 4] for i, c in enumerate(self.rfile.read(size))))

        def send(route, **payload):
            # Deliberately fragment every reply at a non-JSON boundary.
            frame = json.dumps({"route": "@wfm|" + route, "payload": payload}).encode()
            self.wfile.write(bytes([1, 7]) + frame[:7] + bytes([0x80, len(frame)-7]) + frame[7:])

        try:
            self.server.connections += 1
            auth = receive()
            if auth != dict(id=auth["id"], route="@wfm|cmd/auth/signIn", payload=dict(token="fixture-session")):
                return
            send("cmd/auth/signIn:ok")
            send("event/status/set", status="invisible")
            while True:
                packet = receive()
                if packet["route"] != "@wfm|cmd/status/set":
                    return
                self.server.statuses.append(packet["payload"]["status"])
                if self.server.mode == "hold-presence" and packet["payload"]["status"] != "invisible":
                    self.server.sent.set()
                    self.server.release.wait(8)
                if self.server.mode == "deny-withdrawal" and packet["payload"]["status"] == "invisible":
                    send("cmd/status/set:error")
                    self.server.withdrawn.set()
                    return
                send("cmd/status/set:ok", **packet["payload"])
                if packet["payload"]["status"] == "invisible":
                    self.server.withdrawn.set()
        except (ConnectionError, ValueError):
            return

    def handle_api(self):
        if self.path == "/socket":
            return self.presence()
        auth = self.headers.get("Authorization")
        data = self.request_body()
        feed = self.server
        if self.path == "/v1/auth/signin":
            if auth != "JWT" or data != {"auth_type": "header", "email": "a@test", "password": "fixture-password"}:
                return self.reply(400, {})
            return self.reply(200, {}, "JWT fixture-initial")
        if self.path == "/v2/me" and auth in ("Bearer fixture-initial", "Bearer fixture-session"):
            feed.checked.set()
            if feed.profile_status != 200:
                return self.reply(feed.profile_status, {})
            return self.reply(200, {"data": {"id": feed.user, "ingameName": "User",
                                             "verification": feed.verified}}, "Bearer fixture-session")
        if auth != "Bearer fixture-session":
            return self.reply(401, {})
        if self.path == "/v2/orders/my":
            feed.orders_read.set()
            return self.reply(200, {"data": feed.orders})
        feed.issued.append((self.command, self.path, data))
        if feed.mode == "reject":
            return self.reply(422, {"error": "invalid"})
        if feed.mode != "lost":
            if self.path == "/v2/order":
                feed.orders.append(dict(data, id="o2"))
            elif self.path == "/v2/order/o1/close":
                feed.orders[0]["quantity"] -= data["quantity"]
            elif self.path == "/v2/orders/group/all":
                for row in feed.orders:
                    if data.get("type", row["type"]) == row["type"]:
                        row["visible"] = data["visible"]
            elif self.path == "/v2/order/o1" and self.command == "PATCH":
                feed.orders[0].update(data)
            elif self.path == "/v2/order/o1" and self.command == "DELETE":
                del feed.orders[0]
            else:
                return self.reply(404, {})
        feed.sent.set()
        if feed.mode == "pause":
            feed.release.wait(10)
        if feed.mode in ("lost", "dropped"):
            self.connection.shutdown(socket.SHUT_RDWR)
            return
        self.reply(200, {"data": {"ok": True}})

    do_GET = do_POST = do_PATCH = do_DELETE = handle_api


def cursor(reply):
    return re.search(r"cursor \{([^}]+)\}", reply)[1]


def change(mark, identity, action, user="a"):
    return f'edit {{ account:"{user}" expected {{{mark}}} identity:"{identity}" {action} }}'


def lookup(identity, user="a"):
    return f'lookup {{ account:"{user}" identity:"{identity}" }}'


LOGIN = 'login {email:"a@test" password:"fixture-password"}'
CLOSE = 'close {id:"o1" quantity:1}'
CREATE = 'create {item:"i1" side:SELL platinum:25 quantity:3 visible:true}'


def market_provider(case):
    feed = ThreadingHTTPServer(("127.0.0.1", 0), Market)
    feed.orders = [dict(id="o1", itemId="i1", type="sell", platinum=25, quantity=3, visible=True)]
    feed.sent = threading.Event()
    feed.checked = threading.Event()
    feed.orders_read = threading.Event()
    feed.release = threading.Event()
    feed.connections = 0
    feed.withdrawn = threading.Event()
    feed.statuses = []
    feed.issued = []
    feed.user = "a"
    feed.profile_status = 200
    feed.verified = True
    feed.mode = "ok"
    threading.Thread(target=feed.serve_forever, args=(0.02,), daemon=True).start()
    case.addCleanup(feed.server_close)
    case.addCleanup(feed.shutdown)
    case.addCleanup(feed.release.set)
    return feed


class AccountFixture(n.Harness, unittest.TestCase):
    def setUp(self):
        self.feed = market_provider(self)
        super().setUp()

    def start(self):
        env = dict(os.environ, RETINUE_TEST_MARKET_PORT=str(self.feed.server_port), NO_PROXY="127.0.0.1")
        self.server = n.start_daemon(self.root, env=env)
        self.desktop = self.attach()

    def attach(self):
        peer = self.connect()
        peer.settimeout(8)
        peer.sendall(n.encode("attach_desktop {}"))
        self.assertIn("desktop_lease", n.receive(peer))
        return peer

    def market(self, operation="read {}", peer=None):
        peer = peer or self.desktop
        peer.sendall(n.encode("market {" + operation + "}"))
        reply = n.receive(peer)
        self.assertNotIn("fixture-", reply)
        return reply


class Accounts(AccountFixture):
    def test_scope_rotation_and_sign_out(self):
        self.assertIn("CONFLICT", self.market(LOGIN, self.connect()))
        self.assertIn("INVALID", self.market(LOGIN.replace("fixture-password", "wrong")))
        self.assertNotIn("account:", self.market())
        mark = cursor(self.market(LOGIN))
        token = self.root / f"fixture-{self.feed.server_port}"
        self.assertEqual(token.stat().st_mode & 0o777, 0o600)
        self.assertEqual(token.read_text(), "a\nfixture-session")
        self.assertEqual(cursor(self.market()), mark)
        self.assertIn("CONFLICT", self.market(change(mark, n.identity(1), CLOSE, "b")))
        self.assertIn("INVALID", self.market(change(mark, n.identity(1), 'remove:"../wrong"')))
        self.assertIn("INVALID", self.market(change(mark, n.identity(1), CREATE.replace("visible:true", ""))))
        self.assertFalse(self.feed.issued)
        self.stop()
        self.start()
        self.assertIn("CONFLICT", self.market(f"logout {{expected {{{mark}}}}}"))
        fresh = self.market()
        self.assertIn('account: "a"', fresh)
        self.assertNotIn("account:", self.market(f"logout {{expected {{{cursor(fresh)}}}}}"))
        self.assertFalse(token.exists())

    def test_current_order_precondition_and_receipt(self):
        mark = cursor(self.market(LOGIN))
        self.feed.orders[0]["quantity"] = 2
        self.assertIn("CONFLICT", self.market(change(mark, n.identity(1), CLOSE)))
        self.assertFalse(self.feed.issued)
        fresh = cursor(self.market())
        key = n.identity(2)
        body = change(fresh, key, CLOSE)
        self.assertIn("CONFIRMED", self.market(body))
        self.assertIn("CONFIRMED", self.market(body))
        self.assertIn("REUSED_ID", self.market(body.replace("quantity:1", "quantity:2")))
        self.assertEqual(self.feed.issued, [("POST", "/v2/order/o1/close", dict(quantity=1))])
        self.assertNotIn(b"fixture-session", self.db.read_bytes())
        self.assertNotIn(b"fixture-password", self.db.read_bytes())
        self.feed.mode = "reject"
        rejected = change(cursor(self.market()), n.identity(3), 'remove:"o1"')
        self.assertIn("REJECTED", self.market(rejected))
        self.assertIn("REJECTED", self.market(rejected))
        self.assertEqual(len(self.feed.issued), 2)

    def test_crash_after_remote_acceptance(self):
        mark = cursor(self.market(LOGIN))
        key = n.identity(4)
        request = change(mark, key, CREATE)
        self.feed.mode = "pause"
        self.desktop.sendall(n.encode("market {" + request + "}"))
        self.assertTrue(self.feed.sent.wait(5))
        with sqlite3.connect(self.db) as db:
            self.assertEqual(db.execute("SELECT identity,state FROM remote_effect").fetchall(), [(key, 0)])
        self.assertIn("BUSY", self.market(peer=self.attach()))
        self.stop(crash=True)
        self.feed.release.set()
        self.start()
        self.assertEqual(self.market().count("orders {"), 2)
        self.assertIn("OBSERVED", self.market(request))
        self.assertIn("OBSERVED", self.market(lookup(key)))
        self.assertEqual(len(self.feed.issued), 1)

    def test_disconnect_does_not_cancel_an_accepted_change(self):
        mark = cursor(self.market(LOGIN))
        key = n.identity(5)
        self.feed.mode = "pause"
        self.desktop.sendall(n.encode("market {" + change(mark, key, CLOSE) + "}"))
        self.assertTrue(self.feed.sent.wait(5))
        self.desktop.close()
        self.desktop = self.attach()
        self.assertIn("BUSY", self.market(lookup(key)))
        self.feed.release.set()
        deadline = time.monotonic() + 5
        while True:
            result = self.market(lookup(key))
            if "BUSY" not in result or time.monotonic() >= deadline:
                break
            time.sleep(0.01)
        self.assertIn("CONFIRMED", result)
        self.assertEqual(len(self.feed.issued), 1)

    def test_unknown_is_not_success_or_automatic_retry(self):
        mark = cursor(self.market(LOGIN))
        key = n.identity(6)
        self.feed.mode = "lost"
        request = change(mark, key, CREATE)
        reply = self.market(request)
        self.assertIn("effect {", reply)
        self.assertNotIn("CONFIRMED", reply)
        # A matching listing already existed. Its count did not change.
        account = self.market()
        self.assertIn(f'unresolved: "{key}"', account)
        self.assertIn("CONFLICT", self.market(change(cursor(account), n.identity(7), CLOSE)))
        self.assertIn("CONFLICT", self.market(lookup(key, "b")))
        self.assertEqual(len(self.feed.issued), 1)
        review = 'review { change {account:"a" identity:"' + key + '"} expected {' + cursor(account) + '} }'
        self.assertIn("REVIEWED", self.market(review))
        self.assertIn("REVIEWED", self.market(request))
        self.assertNotIn("unresolved", self.market())
        self.assertEqual(len(self.feed.issued), 1)

    def test_partial_lot_rejects_create_and_term_changes(self):
        self.feed.orders[0].update(quantity=7, perTrade=3, rank=0)
        mark = cursor(self.market(LOGIN))
        actions = (
            'create {item:"i1" side:SELL platinum:25 quantity:7 per_trade:3 visible:true}',
            'update {id:"o1" item:"i1" side:SELL platinum:25 quantity:8 per_trade:3 rank:0 visible:false}',
            'update {id:"o1" item:"i1" side:SELL platinum:26 quantity:7 per_trade:3 rank:0 visible:false}',
            'update {id:"o1" item:"i1" side:SELL platinum:25 quantity:7 per_trade:3 rank:1 visible:false}',
        )
        for index, action in enumerate(actions, 11):
            self.assertIn("INVALID", self.market(change(mark, n.identity(index), action)))
        self.assertFalse(self.feed.issued)

    def test_visibility_only_normalizes_implicit_single_unit_lots(self):
        mark = cursor(self.market(LOGIN))
        self.feed.orders[0]["perTrade"] = 1
        hide = 'update {id:"o1" item:"i1" side:SELL platinum:25 quantity:3 visible:false}'
        self.assertIn("CONFIRMED", self.market(change(mark, n.identity(19), hide)))
        self.assertEqual(self.feed.issued, [("PATCH", "/v2/order/o1", dict(visible=False))])

    def test_partial_lot_visibility_only(self):
        self.feed.orders[0].update(quantity=7, perTrade=3, rank=0)
        original = self.feed.orders[0].copy()
        mark = cursor(self.market(LOGIN))
        hide = 'update {id:"o1" item:"i1" side:SELL platinum:25 quantity:7 per_trade:3 rank:0 visible:false}'
        request = change(mark, n.identity(15), hide)
        self.assertIn("CONFIRMED", self.market(request))
        self.assertIn("CONFIRMED", self.market(request))
        self.assertEqual(self.feed.issued, [("PATCH", "/v2/order/o1", dict(visible=False))])
        self.assertEqual(self.feed.orders, [dict(original, visible=False)])
        show = hide.replace("visible:false", "visible:true")
        self.assertIn("CONFLICT", self.market(change(mark, n.identity(16), show)))
        self.assertIn("CONFIRMED", self.market(change(cursor(self.market()), n.identity(17), show)))
        self.assertEqual(self.feed.issued[1:], [("PATCH", "/v2/order/o1", dict(visible=True))])
        self.assertEqual(self.feed.orders, [original])

    def test_order_fields_and_visibility(self):
        mark = cursor(self.market(LOGIN))
        action = ('update {id:"o1" item:"i1" side:SELL platinum:14 quantity:6 visible:false '
                  'per_trade:3 rank:0 subtype:"intact" amber_stars:2 cyan_stars:0 charges:4}')
        self.assertIn("CONFIRMED", self.market(change(mark, n.identity(8), action)))
        self.assertEqual(self.feed.issued[-1], ("PATCH", "/v2/order/o1",
            dict(platinum=14, quantity=6, visible=False, perTrade=3, rank=0, subtype="intact",
                 amberStars=2, cyanStars=0, charges=4)))
        action = 'visibility {side:SELL visible:true}'
        self.assertIn("CONFIRMED", self.market(change(cursor(self.market()), n.identity(9), action)))
        self.assertEqual(self.feed.issued[-1], ("PATCH", "/v2/orders/group/all", dict(type="sell", visible=True)))
        self.assertIn("CONFIRMED", self.market(change(cursor(self.market()), n.identity(10), 'remove:"o1"')))
        self.assertNotIn("orders {", self.market())

    def test_malformed_orders_do_not_look_empty(self):
        self.market(LOGIN)
        self.feed.orders = [{"id": "broken"}]
        rejected = self.market()
        self.assertIn("issue: PROVIDER_UNAVAILABLE", rejected)
        self.assertNotIn("orders {", rejected)
        self.feed.orders = []
        self.assertIn('account: "a"', self.market())

    def test_unverified_and_expired_sessions_are_not_successful_logins(self):
        token = self.root / f"fixture-{self.feed.server_port}"
        self.feed.verified = False
        denied = self.market(LOGIN)
        self.assertIn("issue: UNVERIFIED", denied)
        self.assertNotIn("account:", denied)
        self.assertFalse(token.exists())
        self.feed.verified = True
        self.assertIn('account: "a"', self.market(LOGIN))
        self.feed.profile_status = 401
        self.assertIn("issue: EXPIRED", self.market())
        self.assertFalse(token.exists())
        self.feed.profile_status = 200
        self.assertNotIn("issue:", self.market(LOGIN))

    def test_sign_out_after_unavailable_or_mismatched_identity_without_publishing_orders(self):
        before = cursor(self.market(LOGIN))
        self.feed.user = "b"
        failure = self.market()
        self.assertIn("issue: PROVIDER_UNAVAILABLE", failure)
        self.assertNotIn("account:", failure)
        self.assertIn("CONFLICT", self.market(f"logout {{expected {{{before}}}}}"))
        self.stop()
        self.feed.profile_status = 503
        self.start()
        fresh = self.market()
        self.assertIn("issue: PROVIDER_UNAVAILABLE", fresh)
        self.assertNotIn("orders {", fresh)
        result = self.market(f"logout {{expected {{{cursor(fresh)}}}}}")
        self.assertNotIn("issue:", result)
        self.assertFalse((self.root / f"fixture-{self.feed.server_port}").exists())
        self.assertFalse(self.feed.issued)

class Presence(AccountFixture):
    def watch(self, previous=None):
        position = "" if previous is None else "applied {" + cursor(previous) + "}"
        return self.market('watch { account:"a" ' + position + '}')

    def until_status(self, wanted):
        result = self.watch()
        for _ in range(8):
            if f"status: {wanted}" in result and "phase: READY" in result:
                return result
            result = self.watch(result)
        self.fail(result)

    def test_automatic_presence_follows_only_warframe_and_restores_after_restart(self):
        self.market(LOGIN)
        status = self.watch()
        set_auto = 'set_presence { account:"a" mode:AUTO expected {' + cursor(status) + '} }'
        self.assertIn("mode: AUTO", self.market(set_auto))
        self.assertIn("CONFLICT", self.market(set_auto))
        self.assertIn("POE2", attach(self.connect(), game="POE2"))
        self.assertNotIn("phase:", self.watch())
        self.assertEqual(self.feed.connections, 0)
        game = self.connect()
        self.assertIn("WARFRAME", attach(game))
        active = self.until_status("INGAME")
        game.close()
        for _ in range(5):
            active = self.watch(active)
            if "phase:" not in active:
                break
        self.assertNotIn("phase:", active)
        self.assertEqual(self.feed.statuses, ["ingame", "invisible"])
        self.stop()
        self.start()
        self.assertIn("WARFRAME", attach(self.connect()))
        self.assertIn("mode: AUTO", self.until_status("INGAME"))
        self.assertEqual(self.feed.connections, 2)

    def test_manual_visibility_is_only_published_during_a_warframe_session(self):
        self.market(LOGIN)
        for mode in ("ONLINE", "INGAME"):
            with self.subTest(mode=mode):
                self.assertIn('account: "a"', self.market())
                desired = 'set_presence { account:"a" mode:' + mode + ' expected {' + cursor(self.watch()) + '} }'
                self.assertIn("mode: " + mode, self.market(desired))
                connections = self.feed.connections
                self.stop()
                self.start()
                self.assertIn("mode: " + mode, self.watch())
                self.assertIn("POE2", attach(self.connect(), game="POE2"))
                self.assertNotIn("phase:", self.watch())
                self.assertEqual(self.feed.connections, connections)
                game = self.connect()
                self.assertIn("WARFRAME", attach(game))
                active = self.until_status(mode)
                game.close()
                for _ in range(5):
                    active = self.watch(active)
                    if "phase:" not in active:
                        break
                self.assertIn("mode: " + mode, active)
                self.assertNotIn("phase:", active)
                self.assertEqual(self.feed.statuses[-2:], [mode.lower(), "invisible"])

    def save_online(self):
        self.market(LOGIN)
        desired = 'set_presence { account:"a" mode:ONLINE expected {' + cursor(self.watch()) + '} }'
        self.assertIn("mode: ONLINE", self.market(desired))

    def test_identity_mismatch_withdraws_and_blocks_a_game_only_restart(self):
        self.save_online()
        self.assertIn("WARFRAME", attach(self.connect()))
        self.until_status("ONLINE")
        self.feed.user = "b"
        self.assertIn("PROVIDER_UNAVAILABLE", self.market())
        self.assertTrue(self.feed.withdrawn.wait(4))
        self.stop()
        self.start()
        self.desktop.close()
        self.feed.orders_read.clear()
        self.feed.checked.clear()
        self.assertIn("WARFRAME", attach(self.connect()))
        self.assertTrue(self.feed.checked.wait(4))
        self.desktop = self.attach()
        observed = self.watch()
        if "CONFLICT" not in observed:
            observed = self.watch(observed)
        self.assertIn("CONFLICT", observed)
        self.assertFalse(self.feed.orders_read.is_set())
        self.assertEqual(self.feed.connections, 1)
        self.feed.user = "a"
        self.assertIn('account: "a"', self.market())
        self.until_status("ONLINE")
        self.assertEqual(self.feed.statuses, ["online", "invisible", "online"])
        self.assertEqual(self.feed.connections, 2)

    def test_game_only_expiry_is_visible_to_the_next_desktop(self):
        self.save_online()
        self.stop()
        self.start()
        self.desktop.close()
        self.feed.profile_status = 401
        self.feed.checked.clear()
        self.feed.orders_read.clear()
        self.assertIn("WARFRAME", attach(self.connect()))
        self.assertTrue(self.feed.checked.wait(4))
        self.desktop = self.attach()
        status = self.watch()
        if "CONFLICT" not in status:
            status = self.watch(status)
        self.assertIn("CONFLICT", status)
        self.assertIn("issue: EXPIRED", self.market())
        self.assertFalse(self.feed.orders_read.is_set())
        self.assertEqual(self.feed.connections, 0)

    def test_withdrawal_error_does_not_block_next_game(self):
        self.save_online()
        game = self.connect()
        self.assertIn("WARFRAME", attach(game))
        status = self.until_status("ONLINE")
        self.feed.mode = "deny-withdrawal"
        game.close()
        self.assertTrue(self.feed.withdrawn.wait(4))
        for _ in range(4):
            status = self.watch(status)
            if "phase:" not in status:
                break
        self.assertNotIn("phase:", status)
        self.feed.mode = "ok"
        self.assertIn("WARFRAME", attach(self.connect()))
        self.until_status("ONLINE")
        self.assertEqual(self.feed.statuses, ["online", "invisible", "online"])

    def test_account_refresh_retries_a_repaired_preference(self):
        self.save_online()
        self.stop()
        path = self.root / f"fixture-{self.feed.server_port}-presence-a"
        path.chmod(0o644)
        self.start()
        self.assertIn("STORAGE", self.watch())
        path.chmod(0o600)
        self.assertIn('account: "a"', self.market())
        self.assertIn("mode: ONLINE", self.watch())
        self.assertEqual(self.feed.connections, 0)

    def test_last_game_withdraws_even_if_the_visible_ack_arrives_after_both_clients_close(self):
        self.save_online()
        self.feed.mode = "hold-presence"
        game = self.connect()
        self.assertIn("WARFRAME", attach(game))
        self.assertTrue(self.feed.sent.wait(4))
        self.desktop.close()
        game.close()
        deadline = time.monotonic() + 3
        while True:
            status = self.query("read_service {}")
            if "desktops:" not in status and "games:" not in status:
                break
            self.assertLess(time.monotonic(), deadline, status)
        self.desktop = self.attach()
        self.assertIn("mode: ONLINE", self.watch())
        self.feed.release.set()
        self.assertTrue(self.feed.withdrawn.wait(4))
        self.assertEqual(self.feed.statuses, ["online", "invisible"])
        self.assertEqual(self.feed.connections, 1)

    def previous_visibility(self, value):
        path = self.root / "games/warframe/market-presence.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)
        path.chmod(0o600)
        return path

    def test_unscoped_visibility_never_publishes_before_acceptance(self):
        old = self.previous_visibility('{"mode":"online"}')
        self.market(LOGIN)
        status = self.watch()
        self.assertIn("previous_mode: ONLINE", status)
        self.assertNotRegex(status, r"(?m)^  (mode|phase):")
        self.assertEqual(self.feed.connections, 0)
        self.assertFalse(self.feed.statuses)
        accept = 'set_presence { account:"a" mode:ONLINE expected {' + cursor(status) + '} }'
        self.assertIn("CONFLICT", self.market(accept.replace('account:"a"', 'account:"b"')))
        self.assertEqual(self.feed.connections, 0)
        self.assertNotIn("previous_mode:", self.market(accept))
        self.assertIn("mode: ONLINE", self.watch())
        self.assertEqual(self.feed.connections, 0)
        self.assertIn("WARFRAME", attach(self.connect()))
        self.assertIn("mode: ONLINE", self.until_status("ONLINE"))
        self.assertIn("CONFLICT", self.market(accept))
        self.assertEqual(old.read_text(), '{"mode":"online"}')
        self.assertEqual(self.feed.statuses, ["online"])

    def test_keep_invisible_is_durable_and_consumes_the_offer_once(self):
        self.previous_visibility('{"mode":"ingame"}')
        self.market(LOGIN)
        status = self.watch()
        self.assertIn("previous_mode: INGAME", status)
        keep = 'set_presence {account:"a" mode:INVISIBLE expected {' + cursor(status) + '} }'
        self.assertNotIn("previous_mode:", self.market(keep))
        self.assertIn("CONFLICT", self.market(keep))
        self.stop()
        self.start()
        self.assertNotIn("previous_mode:", self.watch())
        self.market(f"logout {{expected {{{cursor(self.market())}}}}}")
        self.feed.user = "b"
        self.assertIn('account: "b"', self.market(LOGIN))
        second = self.market('watch {account:"b"}')
        self.assertIn('account: "b"', second)
        self.assertNotIn("previous_mode:", second)
        self.assertEqual(self.feed.connections, 0)

    def test_unreadable_invalid_or_superseded_visibility_is_not_a_choice(self):
        path = self.previous_visibility('{"mode":"online"}')
        path.chmod(0o644)
        self.market(LOGIN)
        self.assertNotIn("previous_mode:", self.watch())
        for text in ('{"mode":"auto","mode":"online"}', '{"mode":7}', '{"mode":"invalid"}', 'bad'):
            self.stop()
            self.previous_visibility(text)
            self.start()
            self.assertNotIn("previous_mode:", self.watch())
        current = self.watch()
        change_mode = 'set_presence {account:"a" mode:AUTO expected {' + cursor(current) + '} }'
        self.assertIn("CONFLICT", self.market(change_mode))
        self.assertIn('account: "a"', self.market())
        self.assertIn("mode: AUTO", self.market(change_mode))
        self.stop()
        self.previous_visibility('{"mode":"online"}')
        self.start()
        self.assertNotIn("previous_mode:", self.watch())
        self.assertIn("mode: AUTO", self.watch())
        self.assertEqual(self.feed.connections, 0)

    def test_failed_assignment_cannot_activate_visibility(self):
        self.previous_visibility('{"mode":"auto"}')
        self.market(LOGIN)
        status = self.watch()
        self.assertIn("previous_mode: AUTO", status)
        blocked = self.root / f"fixture-{self.feed.server_port}-presence-a.new"
        blocked.mkdir()
        self.assertIn("STORAGE", self.market(
            'set_presence { account:"a" mode:ONLINE expected {' + cursor(status) + '} }'))
        self.assertEqual(self.watch(), status)
        self.stop()
        self.start()
        self.assertIn("previous_mode: AUTO", self.watch())
        self.assertEqual(self.feed.connections, 0)


if __name__ == "__main__":
    unittest.main(argv=[__file__, *cases])
