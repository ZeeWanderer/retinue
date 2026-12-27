"""Exercise the Market extension protocol independently of the local protobuf client."""
import base64
import hashlib
import json
import os
import select
import socket
import subprocess
import time
import unittest
from pathlib import Path

import notifications as n
from exile import after, publish, sample
from foundry import attach

KEY = hashlib.sha256(b"Trade%20League/ABC123").hexdigest()
OTHER = hashlib.sha256(b"Standard/ABCD").hexdigest()
ORIGIN = "chrome-extension://" + "a" * 32
FIREFOX = "moz-extension://00112233-4455-6677-8899-aabbccddeeff"
ROUTE = "/retinue/poe2/listings"


def interest(*keys):
    return "set_live_searches {" + "".join(f'keys:"{key}" ' for key in keys) + "}"


def packet(data, kind=1, final=True):
    mask = os.urandom(4)
    payload = data.encode()
    assert len(payload) < 126
    return (bytes([kind | (128 if final else 0), 128 | len(payload)]) + mask
            + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))


def signal(key=KEY, count=2):
    return json.dumps(dict(key=key, count=count))


class Live(n.Harness, unittest.TestCase):
    def start(self):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.address = probe.getsockname()
        env = dict(os.environ, RETINUE_TEST_LISTINGS_PORT=str(self.address[1]))
        self.server = n.start_daemon(self.root, env=env)
        self.player = self.connect()
        self.assertIn("POE2", attach(self.player, game="POE2"))
        self.assertIn("receipt {", publish(self.player, sample(1)))

    def listener_closed(self):
        deadline = time.monotonic() + 1
        while True:
            with socket.socket() as probe:
                probe.settimeout(0.2)
                if probe.connect_ex(self.address) != 0:
                    return
            self.assertLess(time.monotonic(), deadline)
            time.sleep(0.005)

    def watch(self, current):
        peer = self.connect()
        peer.sendall(n.encode("watch_live_searches {applied {" + after(current) + "}}"))
        return peer

    def browser(self, origin=ORIGIN, host=None, path=ROUTE, allow=True):
        client = socket.create_connection(self.address, timeout=2)
        self.addCleanup(client.close)
        nonce = base64.b64encode(os.urandom(16)).decode()
        headers = (f"GET {path} HTTP/1.1\r\nHost: {host or '127.0.0.1:'+str(self.address[1])}\r\n"
                   f"Origin: {origin}\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
                   f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {nonce}\r\n\r\n")
        client.sendall(headers.encode())
        response = b""
        try:
            while b"\r\n\r\n" not in response:
                block = client.recv(1024)
                if not block:
                    break
                response += block
                self.assertLess(len(response), 8192)
        except ConnectionResetError:
            pass
        self.assertEqual(response.startswith(b"HTTP/1.1 101"), allow)
        return client

    def send(self, client, data, allow=True):
        try:
            client.sendall(data)
            reply = client.recv(4, socket.MSG_WAITALL)
        except ConnectionResetError:
            reply = b""
        self.assertEqual(reply == b"\x81\x02ok", allow)
        client.close()

    def test_game_lease_and_explicit_activation(self):
        wf = self.connect()
        self.assertIn("WARFRAME", attach(wf))
        for peer in (self.connect(), wf):
            self.assertIn("CONFLICT", publish(peer, interest(KEY)))
        for keys in ((KEY, KEY), ("short",), ("Z" * 64,), tuple(f"{i:064x}" for i in range(21))):
            self.assertIn("INVALID", publish(self.player, interest(*keys)))
        self.listener_closed()
        initial = publish(self.player, interest(KEY))
        self.assertIn("active: true", initial)
        pending = self.watch(initial)
        self.send(self.browser(), packet(signal(count=0)))
        self.assertFalse(select.select([pending], [], [], 0.03)[0])
        data = signal()
        self.send(self.browser(FIREFOX), packet(data[:26], final=False) + packet(data[26:], kind=0))
        updated = n.receive(pending)
        self.assertIn(KEY, updated)
        self.assertIn("count: 2", updated)
        self.assertEqual(n.receive(self.watch(initial)), updated)
        pending = self.watch(updated)
        self.player.close()
        lost = n.receive(pending)
        self.assertNotIn("active: true", lost)
        self.assertNotIn(KEY, lost)
        self.assertIn("gap: true", lost)
        self.listener_closed()
        self.assertIn("CONFLICT", publish(wf, interest(KEY)))

    def test_invalid_browser_requests_and_registration_replacement(self):
        first = publish(self.player, interest(KEY))
        pending = self.watch(first)
        for options in (dict(origin="https://pathofexile2.com"), dict(path=ROUTE + "?x=1"),
                        dict(origin=ORIGIN + "\r\nOrigin: " + FIREFOX), dict(host="localhost")):
            self.browser(allow=False, **options).close()
        for data in (packet(signal(OTHER)), packet(signal(count=101)), packet(signal(), kind=2),
                     packet(signal()[:-1] + ',"extra":true}'), packet(signal(count=-1)),
                     packet(" " * 80, final=False) + packet(signal(), kind=0)):
            self.send(self.browser(), data, allow=False)
        self.assertFalse(select.select([pending], [], [], 0.03)[0])
        previous = self.browser()
        current = publish(self.player, interest(KEY, OTHER))
        self.assertIn("gap: true", n.receive(pending))
        self.send(previous, packet(signal()), allow=False)
        self.send(self.browser(), packet(signal(OTHER, 4)))
        update = n.receive(self.watch(current))
        self.assertIn(OTHER, update)
        self.assertNotIn(KEY, update)
        self.assertIn("receipt {", publish(self.player, sample(2, name="Two")))
        self.assertIn("gap: true", n.receive(self.watch(update)))
        self.listener_closed()

    def test_listener_failure_does_not_end_player_session(self):
        with socket.socket() as occupied:
            occupied.bind(self.address)
            occupied.listen()
            self.assertIn("PROVIDER", publish(self.player, interest(KEY)))
            self.assertIn("receipt {", publish(self.player, sample(2)))
        deadline = time.monotonic() + 2
        while "BUSY" in (reply := publish(self.player, interest(KEY))):
            self.assertLess(time.monotonic(), deadline)
        self.assertIn("active: true", reply)
        self.assertNotIn("active: true", publish(self.player, interest()))
        self.listener_closed()


@unittest.skipUnless(os.environ.get("RETINUE_TEST_CHROMIUM"), "requires extension-capable Chromium")
class Extension(n.Harness, unittest.TestCase):
    def test_background_tab_to_companion_watch(self):
        # Use the shipped extension unchanged, including its loopback port.
        player = self.connect()
        self.assertIn("POE2", attach(player, game="POE2"))
        self.assertIn("receipt {", publish(player, sample(1)))
        initial = publish(player, interest(KEY))
        self.assertIn("active: true", initial, "the extension listener must own port 37282")
        script = Path(__file__).resolve().parents[2] / "tools/poe2-live/browser.test.mjs"
        subprocess.run(["node", script], timeout=32, check=True)
        with self.connect() as peer:
            peer.sendall(n.encode("watch_live_searches {applied {" + after(initial) + "}}"))
            update = n.receive(peer)
            self.assertIn(KEY, update)
            self.assertEqual(update.count("count:"), 1)
            self.assertIn("count: 2", update)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
