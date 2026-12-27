"""Shared original-image cache. Only exercise a private daemon and its local feed."""
import hashlib
import os
import re
import unittest
from unittest.mock import patch

import notifications as n
from feed import LocalFeed, PIXEL

MEASURE = "artwork_cache { action:MEASURE }"
REQUEST = 'read_image { source: WF_MARKET name:"items/images/en/part.png" }'
COIN = 'read_image { source:POE_CDN name:"image/coin.png" }'
OTHER = PIXEL + b"second version"


class Artwork(LocalFeed, n.Harness, unittest.TestCase):
    def measure(self, game):
        usage = self.query(f"artwork_cache {{ action:MEASURE_GAME game:{game} }}")
        self.assertIn(f"game: {game}", usage)
        self.assertIn(f'directory: "{self.root / "artwork"}"', usage)
        return usage

    def clear_request(self, game=None):
        measured = self.measure(game) if game else self.query(MEASURE)
        epoch = int(re.search(r"epoch: (\d+)", measured)[1])
        if game:
            return f"artwork_cache {{ action:CLEAR_GAME game:{game} epoch:{epoch} }}"
        return f"artwork_cache {{ action:CLEAR epoch:{epoch} }}"

    def test_artwork_is_pinned_by_content_and_repairable_on_disk(self):
        request = 'read_image { source: WF_MARKET name:"items/images/en/part.png" }'
        first = self.connect()
        first.sendall(n.encode(request))
        digest = hashlib.sha256(PIXEL).hexdigest()
        self.assertIn(digest, self.query(request))
        self.assertIn(digest, n.receive(first))
        path = self.root / "artwork" / "objects" / digest
        self.assertEqual(path.read_bytes(), PIXEL)
        self.assertIn(digest, self.query(request))
        self.assertEqual(self.feed.requests.count("/1/items/images/en/part.png"), 1)
        path.write_bytes(b"broken")
        self.assertIn(digest, self.query(request))
        self.assertEqual(path.read_bytes(), PIXEL)
        self.assertEqual(self.feed.requests.count("/1/items/images/en/part.png"), 2)
        self.assertIn("INVALID", self.query('read_image { source:WF_MARKET name:"items/images/../bad" }'))
        self.assertIn("PROVIDER", self.query('read_image { source:POE_CDN name:"image/bad.png" }'))

    def test_clear_targets_only_owned_files_and_counts_shared_objects_once(self):
        self.assertIn("artwork_usage", self.query(MEASURE))
        self.query(REQUEST)
        self.feed.responses["/4/image/coin.png"] = (200, PIXEL)
        self.assertIn("image {", self.query(COIN))
        objects = self.root / "artwork/objects"
        keep = self.root / "unrelated"
        keep.write_bytes(b"user")
        link = objects / ("a" * 64)
        link.symlink_to(keep)
        (objects / "partial.tmp").write_bytes(b"unfinished")
        directory = objects / ("b" * 64)
        directory.mkdir()
        (directory / "config").write_bytes(b"mine")
        usage = self.query(MEASURE)
        size = len(PIXEL) + 2 * 64
        self.assertIn("files: 3", usage)
        self.assertIn("images: 1", usage)
        self.assertIn(f"bytes: {size}", usage)
        self.assertIn("INVALID", self.query("artwork_cache {}"))
        self.assertIn("INVALID", self.query("artwork_cache { action:CLEAR }"))
        clear = self.clear_request()
        self.assertIn("CONFLICT", self.query(re.sub(r"epoch:\d+", "epoch:1" if "epoch:1 " not in clear else "epoch:2", clear)))
        self.assertIn(f"cleared_bytes: {size}", self.query(clear))
        self.assertIn("cleared_bytes: 0", self.query(clear))
        self.assertNotIn("files:", self.query(MEASURE))
        self.assertEqual(keep.read_bytes(), b"user")
        self.assertTrue(link.is_symlink())
        self.assertEqual((objects / "partial.tmp").read_bytes(), b"unfinished")
        self.assertEqual((directory / "config").read_bytes(), b"mine")
        self.assertIn("image {", self.query(REQUEST))
        self.assertEqual(self.feed.requests.count("/1/items/images/en/part.png"), 2)

    def test_game_clear_preserves_an_offline_shared_original(self):
        self.feed.responses.update({
            "/2/frame.png": (200, OTHER),
            "/3/1.webp": (200, PIXEL),
            "/4/image/coin.png": (200, PIXEL),
        })
        for request in (REQUEST, 'read_image { source:WF_CATALOG name:"frame.png" }',
                        'read_image { source:WF_LEVEL name:"1.webp" }', COIN):
            self.assertIn("image {", self.query(request))
        self.feed.responses["/4/image/coin.png"] = (503, b"offline")
        wf = self.measure("WARFRAME")
        self.assertIn("files: 5", wf)
        self.assertIn("images: 2", wf)
        self.assertIn(f"bytes: {3 * 64 + len(PIXEL) + len(OTHER)}", wf)
        poe = self.measure("POE2")
        self.assertIn("files: 2", poe)
        self.assertIn("images: 1", poe)
        self.assertIn(f"bytes: {64 + len(PIXEL)}", poe)
        self.assertIn("images: 2", self.query(MEASURE))

        cleared = self.query(self.clear_request("WARFRAME"))
        self.assertIn("game: WARFRAME", cleared)
        self.assertIn(f'directory: "{self.root / "artwork"}"', cleared)
        self.assertIn(f"cleared_bytes: {3 * 64 + len(OTHER)}", cleared)
        self.assertNotIn("files:", self.measure("WARFRAME"))
        self.assertIn("files: 2", self.query(MEASURE))
        self.assertIn(hashlib.sha256(PIXEL).hexdigest(), self.query(COIN))
        self.assertEqual(self.feed.requests.count("/4/image/coin.png"), 1)
        cleared = self.query(self.clear_request("POE2"))
        self.assertIn("game: POE2", cleared)
        self.assertIn(f"cleared_bytes: {64 + len(PIXEL)}", cleared)
        self.assertNotIn("files:", self.query(MEASURE))

    def test_invalid_or_ambiguous_game_never_widens_a_clear(self):
        self.assertIn("image {", self.query(REQUEST))
        epoch = re.search(r"epoch: (\d+)", self.measure("WARFRAME"))[1]
        for action in ("MEASURE game:WARFRAME", "MEASURE_GAME", "MEASURE_GAME game:ARC",
                       "CLEAR_GAME game:WARFRAME", f"CLEAR_GAME epoch:{epoch}",
                       f"CLEAR_GAME game:ARC epoch:{epoch}", f"CLEAR game:POE2 epoch:{epoch}"):
            with self.subTest(action=action):
                self.assertIn("INVALID", self.query(f"artwork_cache {{ action:{action} }}"))
        self.assertIn("files: 2", self.measure("WARFRAME"))

    def test_scoped_clear_leaves_unrelated_files_and_links_alone(self):
        self.assertIn("image {", self.query(REQUEST))
        sources = self.root / "artwork/sources/warframe"
        unrelated = sources / ("a" * 64)
        unrelated.write_bytes(b"z" * 64)
        outside = self.root / "unrelated"
        outside.write_bytes(hashlib.sha256(PIXEL).hexdigest().encode())
        link = sources / ("b" * 64)
        link.symlink_to(outside)
        loose = self.root / "artwork/objects" / hashlib.sha256(OTHER).hexdigest()
        loose.write_bytes(OTHER)
        self.assertIn("files: 2", self.measure("WARFRAME"))
        cleared = self.query(self.clear_request("WARFRAME"))
        self.assertIn(f"cleared_bytes: {64 + len(PIXEL)}", cleared)
        self.assertEqual(unrelated.read_bytes(), b"z" * 64)
        self.assertTrue(link.is_symlink())
        self.assertTrue(outside.exists())
        self.assertEqual(loose.read_bytes(), OTHER)

    def test_recovery_keeps_unowned_refs_until_verified_offline_acquisition(self):
        self.feed.responses["/4/image/coin.png"] = (200, PIXEL)
        self.assertIn("image {", self.query(REQUEST))
        self.assertIn("image {", self.query(COIN))
        self.stop()
        cache = self.root / "artwork"
        owned = next((cache / "sources/poe2").iterdir())
        legacy = cache / "sources" / owned.name
        owned.rename(legacy)
        os.utime(legacy, (1, 1))
        orphan = cache / "objects" / hashlib.sha256(OTHER).hexdigest()
        orphan.write_bytes(OTHER)
        keep = cache / "objects/unfinished.tmp"
        keep.write_bytes(b"partial")
        link = cache / "objects" / ("f" * 64)
        link.symlink_to(keep)
        self.feed.responses["/4/image/coin.png"] = (503, b"offline")
        feed = f"http://127.0.0.1:{self.feed.server_port}"
        with patch.dict(os.environ, RETINUE_ASSET_FEED=feed, RETINUE_WARFRAME_FEED=feed,
                        NO_PROXY="127.0.0.1"):
            self.start()
        self.assertIn("image {", self.query(REQUEST))
        self.assertFalse(orphan.exists())
        self.assertTrue(link.is_symlink())
        self.assertEqual(keep.read_bytes(), b"partial")
        self.assertNotIn("files:", self.measure("POE2"))
        self.assertIn("cleared_bytes: 0", self.query(self.clear_request("POE2")))
        self.assertIn("cleared_bytes: 64", self.query(self.clear_request("WARFRAME")))
        self.assertTrue(legacy.exists())
        self.assertIn("stale: true", self.query(COIN))
        self.assertEqual(self.feed.requests.count("/4/image/coin.png"), 1)
        self.assertFalse(legacy.exists())
        self.assertEqual(owned.stat().st_mtime, 1)
        self.assertIn("images: 1", self.measure("POE2"))
        self.assertIn(f"cleared_bytes: {64 + len(PIXEL)}", self.query(self.clear_request("POE2")))

    def test_reclaim_after_refresh_waits_for_other_installs(self):
        self.assertIn("image {", self.query(REQUEST))
        cache = self.root / "artwork"
        old = cache / "objects" / hashlib.sha256(PIXEL).hexdigest()
        sources = cache / "sources/warframe"
        os.utime(next(sources.iterdir()), (1, 1))
        self.feed.responses["/2/pending.png"] = (200, PIXEL)
        pending = self.connect()
        pending.sendall(n.encode('read_image { source:WF_CATALOG name:"pending.png" }'))
        self.assertTrue(self.feed.mod_requested.wait(2))
        self.feed.responses["/1/items/images/en/part.png"] = (200, OTHER)
        digest = hashlib.sha256(OTHER).hexdigest()
        self.assertIn(digest, self.query(REQUEST.replace("}", "refresh:true }")))
        self.assertEqual(old.read_bytes(), PIXEL)
        self.feed.mod_release.set()
        self.assertIn("image {", n.receive(pending))
        self.assertIn("images: 2", self.query(MEASURE))
        self.assertEqual(old.read_bytes(), PIXEL)
        for ref in sources.iterdir():
            os.utime(ref, (1, 1))
        self.feed.responses["/2/pending.png"] = (200, OTHER)
        self.assertIn(digest, self.query('read_image { source:WF_CATALOG name:"pending.png" refresh:true }'))
        self.assertIn("files: 3", self.query(MEASURE))
        self.assertFalse(old.exists())

    def test_game_clear_checks_other_source_directory_before_deleting(self):
        self.assertIn("image {", self.query(REQUEST))
        clear = self.clear_request("WARFRAME")
        global_clear = self.clear_request()
        sources = self.root / "artwork/sources"
        other = self.root / "outside"
        other.mkdir()
        keep = other / ("c" * 64)
        keep.write_bytes(hashlib.sha256(PIXEL).hexdigest().encode())
        (sources / "poe2").symlink_to(other, target_is_directory=True)
        self.assertIn("STORAGE", self.query(clear))
        self.assertIn("STORAGE", self.query(global_clear))
        self.assertTrue(keep.exists())
        self.assertIn("files: 2", self.measure("WARFRAME"))

    def test_reject_symlinked_cache_directory_before_removing_the_index(self):
        clear = self.clear_request()
        self.query(REQUEST)
        cache = self.root / "artwork"
        objects = cache / "objects"
        objects.rename(self.root / "moved")
        objects.symlink_to(self.root / "moved", target_is_directory=True)
        self.assertIn("STORAGE", self.query(clear))
        self.assertTrue(any((cache / "sources/warframe").iterdir()))
        self.assertEqual((objects / hashlib.sha256(PIXEL).hexdigest()).read_bytes(), PIXEL)

    def test_clear_drains_old_installs_and_queues_fresh_reads(self):
        clear = self.clear_request()
        self.feed.responses["/2/pending.png"] = (200, PIXEL)
        pending = self.connect()
        pending.sendall(n.encode('read_image { source:WF_CATALOG name:"pending.png" }'))
        self.assertTrue(self.feed.mod_requested.wait(2))
        barrier = self.connect()
        barrier.sendall(n.encode(clear))
        self.assertIn("BUSY", self.query(MEASURE))
        queued = self.connect()
        queued.sendall(n.encode(REQUEST))
        self.feed.mod_release.set()
        self.assertIn("image {", n.receive(pending))
        self.assertIn(f"cleared_bytes: {len(PIXEL)+64}", n.receive(barrier))
        self.assertIn("image {", n.receive(queued))
        self.assertIn("files: 2", self.query(MEASURE))


    def test_fetch_and_client_failures_are_independent_until_their_own_recovery(self):
        import json
        import subprocess
        from foundry import attach

        def issues():
            raw = subprocess.check_output([n.client, "--json", "--socket", self.path, "warframe", "query",
                                           "diagnostics", "--fields", "kind,identity,scope,count,class,reason"],
                                          timeout=5)
            rows = json.loads(raw)["rows"]
            return {(r["scope"], r["identity"]): r for r in rows}

        def outcome(file, ok):
            return 'results {source:WF_CATALOG name:"%s" decoded:%s}' % (file, str(ok).lower())

        def report(*rows):
            return 'report_artwork {' + ' '.join(rows) + '}'

        read = 'read_image {source:WF_CATALOG name:"bad.png"}'
        self.feed.responses["/2/bad.png"] = (404, b"private failure detail")
        self.assertIn("PROVIDER", self.query(read))
        self.assertIn("PROVIDER", self.query('read_image {source:POE_CDN name:"image/missing.png"}'))
        fetch = ("asset_fetch:wfcd:bad.png", "wfcd:bad.png")
        self.assertEqual(list(issues()), [fetch])
        self.assertEqual(issues()[fetch]["kind"], "asset_fetch")
        self.assertNotIn("private failure detail", str(issues()))
        desktop, game, other = self.connect(), self.connect(), self.connect()
        self.assertIn("desktop_lease", self.query("attach_desktop {}", desktop))
        attach(game)
        attach(other, game="POE2")
        bad = outcome("bad.png", False)
        good = outcome("bad.png", True)
        self.assertIn("CONFLICT", self.query(report(bad)))
        self.assertIn("CONFLICT", self.query(report(bad), other))
        for invalid in ([], [bad, good], [bad, outcome("../bad.png", False)],
                        [bad.replace(" decoded:false", "")], [bad.replace("WF_CATALOG", "POE_CDN")],
                        [outcome(str(i) + ".png", False) for i in range(129)]):
            self.assertIn("INVALID", self.query(report(*invalid), desktop))
        self.assertEqual(list(issues()), [fetch])
        extra = outcome("other.png", False)
        self.assertIn("receipt", self.query(report(bad, extra), desktop))
        self.assertIn("receipt", self.query(report(bad), game))
        self.assertIn("receipt", self.query(report(bad), desktop))
        gui = ("client:wfgui", "wfcd:bad.png")
        sibling = ("client:wfgui", "wfcd:other.png")
        hud = ("client:wfcompanion", "wfcd:bad.png")
        before = issues()
        self.assertEqual(set(before), {fetch, gui, sibling, hud})
        self.assertEqual(before[gui]["count"], 2)
        self.assertEqual(before[hud]["count"], 1)
        self.assertEqual(before[hud]["kind"], "asset_decode")
        self.feed.responses["/2/bad.png"] = (200, PIXEL)
        self.assertIn("image {", self.query(read))
        self.assertEqual(set(issues()), {gui, sibling, hud})
        self.assertIn("receipt", self.query(report(good), desktop))
        self.assertEqual(set(issues()), {sibling, hud})
        self.stop()
        self.start()
        self.assertEqual(set(issues()), {sibling, hud})
        desktop, game = self.connect(), self.connect()
        self.query("attach_desktop {}", desktop)
        attach(game)
        self.assertIn("receipt", self.query(report(good), game))
        self.assertIn("receipt", self.query(report(outcome("other.png", True)), desktop))
        self.assertEqual(issues(), {})


    def test_artwork_burst_does_not_consume_all_writer_credits(self):
        import contextlib
        import sqlite3
        import struct
        self.assertIn("image {", self.query(REQUEST))
        peer = self.connect()
        read = n.encode(REQUEST)
        failure = n.encode('read_image {source:WF_CATALOG name:"missing.png"}')
        self.feed.responses["/2/missing.png"] = (404, b"missing")
        edit = self.connect()
        change = n.encode(f'set_notifications {{mode:SESSION mutation_id:"{n.identity(301)}"}}')
        # Hold the writer while a grid of cached images arrives. Do not spend
        # the lock timeout running a separate protobuf compiler for each row.
        with contextlib.closing(sqlite3.connect(self.db)) as lock:
            lock.execute("BEGIN IMMEDIATE")
            for request in [read] * 48 + [failure]:
                peer.sendall(request)
                length, = struct.unpack("!I", n.read_exact(peer, 4))
                n.read_exact(peer, length)
            edit.sendall(change)
            lock.rollback()
        self.assertIn("SESSION", n.receive(edit))
        self.assertIn("wfcd:missing.png", self.query('read_dataset {dataset:"diagnostics"}'))


if __name__ == "__main__":
    unittest.main(argv=[__file__])
