"""Exercise the C++ CLI and a slow subscriber against the same recipe generation."""
import json
import os
from pathlib import Path
import select
import socket
import subprocess
import time
import unittest

import notifications as n


def attach(peer, pid=None, *, game="WARFRAME", mismatch=False):
    pid = pid or os.getpid()
    started = int(Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[19])
    peer.sendall(n.encode(f"attach_game {{ game:{game} pid:{pid} start_ticks:{started + int(mismatch)} }}"))
    return n.receive(peer)


def observe(peer, sequence, counts, part=0, more=False, *, baseline=0):
    rows = "".join(f'counts {{ item:"{item}" owned:{qty} }}' for item, qty in counts)
    peer.sendall(n.encode(f"observe_stock {{ sequence:{sequence} part:{part} more:{int(more)} baseline:{baseline} {rows} }}"))
    return n.receive(peer)


class Foundry(n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.recipes = self.root / "warframe" / "ExportRecipes_en.json"
        self.recipes.parent.mkdir()
        self.client = [n.client, "--socket", self.path, "--json", "warframe", "foundry"]

    def catalog(self, size=1):
        items = [{"uniqueName": f"/Lotus/Types/Recipes/Blueprint{i}", "resultType": f"/Lotus/Items/Test{i}",
                  "ingredients": [{"ItemType": "alloy", "ItemCount": 2},
                                  {"ItemType": "alloy", "ItemCount": 1},
                                  {"ItemType": "plate", "ItemCount": 1}]} for i in range(size)]
        items.append({"uniqueName": "unknown", "resultType": "empty", "ingredients": []})
        self.recipes.write_text(json.dumps({"ExportRecipes": items}))

    def subscribe(self):
        task = subprocess.Popen(self.client + ["--watch"], stdout=subprocess.PIPE)
        self.addCleanup(task.stdout.close)
        self.addCleanup(task.wait, 3)
        self.addCleanup(task.terminate)
        return task.stdout

    def producer(self, pid=None):
        peer = self.connect()
        self.assertIn("game_lease", attach(peer, pid))
        return peer

    def test_idle_page_eviction_is_not_a_player_update(self):
        self.catalog()
        producer = self.producer()
        observe(producer, 1, [("alloy", 3)])
        first = self.query("watch_foundry {}")
        self.assertIn("revision: 2", first)
        time.sleep(6)  # The unused encoded reply is retired after five seconds.
        self.assertEqual(self.query("watch_foundry {}"), first)
        observe(producer, 2, [("alloy", 4)])
        self.assertIn("revision: 3", self.query('read_dataset { dataset:"inventory" }'))

    def test_dataset_pages_bind_one_complete_observation(self):
        client = self.connect()

        def query(terms):
            client.sendall(n.encode(f'read_dataset {{ dataset:"inventory" {terms} }}'))
            return n.receive(client)

        self.assertIn("BUSY", query(""))
        producer = self.producer()
        observe(producer, 1, [("Plate", 2), ("Alloy", 3), ("Iron", 3), ("Unowned", 0)])
        terms = ('filter:"(item=alloy|iron OR \\"Plate\\") NOT owned<2" '
                 'order:"owned" descending:true fields:"item" limit:1')
        page = query(terms)
        self.assertIn("total: 3", page)
        self.assertIn('text: "Alloy"', page)
        self.assertNotIn("count:", page)
        epoch = int(page.split("epoch: ")[1].splitlines()[0])
        rev = int(page.split("revision: ")[1].splitlines()[0])
        next_page = terms + f" offset:1 expected {{ epoch:{epoch} revision:{rev} }}"
        observe(producer, 2, [("Iron", 1)], more=True)
        self.assertIn('text: "Iron"', query(next_page))
        observe(producer, 2, [("Plate", 3)], part=1)
        self.assertIn("CONFLICT", query(next_page))
        for bad in ('filter:"(item~a"', 'filter:"unknown=0"', 'filter:"owned>=a"', 'offset:3',
                    'filter:"NOT"', 'filter:"item=plate|"', 'fields:"owned" fields:"owned"',
                    'filter:"a OR OR b"', 'order:"typo"', 'limit:501'):
            self.assertIn("INVALID", query(bad), bad)

    def test_recipe_queries_do_not_need_a_player(self):
        self.catalog(2)
        client = self.connect()
        client.sendall(n.encode('read_dataset { dataset:"ingredients" filter:"required>1" }'))
        page = n.receive(client)
        self.assertIn("total: 2", page)
        self.assertEqual(page.count("count: 3"), 2)
        self.assertNotIn("plate", page)

    def test_independent_games_share_listener_not_inventory_or_lifetimes(self):
        self.catalog()
        watch = self.subscribe()
        self.assertFalse(json.loads(n.line(watch))["observed"])
        writer = self.producer()
        self.assertIn("published: true", observe(writer, 1, [("alloy", 3), ("plate", 1)]))
        self.assertEqual(json.loads(n.line(watch))["covered"], 1)
        with subprocess.Popen(["sleep", "15"]) as game:
            try:
                poe = self.connect()
                self.assertIn("game: POE2", attach(poe, game.pid, game="POE2"))
                self.assertIn("BUSY", attach(self.connect(), game.pid, game="WARFRAME"))
                self.assertIn("BUSY", attach(self.connect(), game="POE2"))
                self.assertIn("CONFLICT", observe(poe, 1, []))
                self.assertIn("INVALID", attach(self.connect(), game="GAME_UNSPECIFIED"))
            finally:
                game.terminate()
        self.assertEqual(poe.recv(1), b"")
        self.assertEqual(json.loads(subprocess.check_output(self.client, timeout=4))["covered"], 1)
        self.assertIn("published: true", observe(writer, 2, []))
        update = json.loads(n.line(watch))
        self.assertTrue(update["delta"])
        self.assertEqual(update["covered"], 0)
        self.assertIn("game: POE2", attach(self.connect(), game="POE2"))

    def test_abandoned_upload_expires_but_idle_game_keeps_lease(self):
        idle = self.connect()
        self.assertIn("game_lease", attach(idle, game="POE2"))
        writer = self.producer()
        self.assertNotIn("published: true", observe(writer, 1, [("alloy", 3)], more=True))
        writer.settimeout(14)
        self.assertEqual(writer.recv(1), b"")
        self.assertIn("BUSY", attach(self.connect(), game="POE2"))
        self.assertIn("published: true", observe(self.producer(), 1, []))

    def test_process_lifetime_owns_observation(self):
        self.catalog()
        reader = self.connect()
        self.assertIn("CONFLICT", observe(reader, 1, []))
        self.assertIn("EXPIRED", attach(reader, mismatch=True))
        watch = self.subscribe()
        self.assertFalse(json.loads(n.line(watch))["observed"])
        with subprocess.Popen(["sleep", "15"]) as game:
            try:
                writer = self.producer(game.pid)
                self.assertIn("published: true", observe(writer, 1, [("alloy", 3)]))
                self.assertTrue(json.loads(n.line(watch))["observed"])
                self.assertIn("BUSY", attach(reader))
            finally:
                game.terminate()
        self.assertFalse(json.loads(n.line(watch))["observed"])
        self.assertEqual(writer.recv(1), b"")
        self.assertIn("game_lease", attach(reader))
        self.assertIn("published: true", observe(reader, 1, []))
        self.assertTrue(json.loads(n.line(watch))["observed"])

    def test_watch_atomic_inventory_and_restart(self):
        self.catalog()
        watch = self.subscribe()
        report = lambda: json.loads(n.line(watch))
        first = report()
        self.assertEqual(first, dict(revision=1, delta=False, observed=False, recipes=2, materials=2))
        writer = self.producer()
        self.assertNotIn("published: true", observe(writer, 1, [("alloy", 3)], more=True))
        self.assertIn("BUSY", attach(self.connect()))
        self.assertIn("CONFLICT", observe(writer, 1, [], part=2))
        self.assertFalse(select.select([watch], [], [], .05)[0])
        self.assertIn("published: true", observe(writer, 1, [("plate", 1)], part=1))
        self.assertEqual(report(), dict(first, revision=2, observed=True, covered=1))
        self.assertIn("CONFLICT", observe(writer, 1, []))
        observe(writer, 2, [("plate", 1), ("alloy", 2)])
        self.assertEqual(report(), dict(first, revision=3, delta=True, observed=True, covered=0))
        self.assertIn("INVALID", observe(writer, 3, [("a", 1), ("a", 2)]))
        observe(writer, 4, [])
        self.assertEqual(report(), dict(first, revision=4, delta=True, observed=True, covered=0))
        writer.close()
        self.assertEqual(report(), dict(first, revision=5))
        self.stop(crash=True)
        self.start()
        self.assertEqual(report(), first)

    def test_cold_failure_recovery_and_cancellation(self):
        request = n.encode("watch_foundry {}")
        peer = self.connect()
        for _ in range(2):
            peer.sendall(request)
            self.assertIn("STORAGE", n.receive(peer))
            self.recipes.write_text('{"ExportRecipes":[{}]}')
        self.catalog(3000)
        for _ in range(6):
            waiting = self.connect()
            waiting.sendall(request)
            waiting.close()
        self.assertEqual(json.loads(subprocess.check_output(self.client, timeout=4))["recipes"], 3001)
        self.assertEqual(self.call(), "Fissure notifications: off")

    def test_slow_peer_gets_pinned_page_then_resnapshot(self):
        self.catalog(6000)
        writer = self.producer()
        observe(writer, 1, [("plate", 1), ("alloy", 3)])
        slow = self.connect()
        slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        slow.sendall(n.encode("watch_foundry {}", request=77))
        self.assertTrue(select.select([slow], [], [], 3)[0])
        watch = self.subscribe()
        self.assertEqual(json.loads(n.line(watch))["covered"], 6000)
        for sequence in range(2, 6):
            observe(writer, sequence, [("plate", sequence)])
            state = json.loads(n.line(watch))
            self.assertTrue(state["delta"])
            self.assertEqual(state["revision"], sequence+1)
            self.assertEqual(state["covered"], 0)
        self.assertEqual(self.call("session"), "Fissure notifications: session")
        self.assertFalse(select.select([watch], [], [], .05)[0])
        old = n.receive(slow, 4<<20)
        self.assertIn("id: 77", old)
        self.assertIn("covered: 6000", old)
        self.assertIn("revision: 2", old)
        epoch = int(old.split("epoch: ")[1].splitlines()[0])
        def resume(rev):
            slow.sendall(n.encode(f"watch_foundry {{ applied {{ epoch:{epoch} revision:{rev} }} }}"))
            return n.receive(slow, 4<<20)
        new = resume(2)
        self.assertNotIn("base {", new)
        self.assertIn("revision: 6", new)
        self.assertIn("covered: 0", new)
        self.assertIn("recipes {", new)
        observe(writer, 6, [])
        delta = resume(6)
        self.assertIn("base {", delta)
        self.assertIn("revision: 7", delta)
        self.assertIn("balances {", delta)
        self.assertNotIn("owned:", delta)
        self.assertNotIn("recipes {", delta)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
