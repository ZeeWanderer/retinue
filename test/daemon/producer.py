"""Real C++ companion and service; no installed service or live game."""
import json
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import unittest

import gep

companion = sys.argv.pop()
import notifications as n


class Producer(n.Harness, unittest.TestCase):
    def test_republish_after_reload_without_new_game_event(self):
        catalog = self.root / "warframe" / "ExportRecipes_en.json"
        catalog.parent.mkdir()
        ingredients = [{"ItemType": "ingredient0000", "ItemCount": 1},
                       {"ItemType": "ingredient2999", "ItemCount": 3}]
        catalog.write_text(json.dumps({"ExportRecipes": [
            {"uniqueName": "recipe", "resultType": "item", "ingredients": ingredients}
        ]}))
        game = self.root / "Warframe.x64.exe"
        game.write_bytes(gep.executable(0))
        env = dict(os.environ, HOME=str(self.root), XDG_RUNTIME_DIR=str(self.root),
                   RETINUE_SERVICE_SOCKET=self.path, WFCOMPANION_DEV_RELOAD="0")
        env.pop("WFCOMPANION_RELOAD_FD", None)
        controller = Path(__file__).resolve().parents[1] / "wfcompanion" / "companion.py"
        cli = [n.client, "--socket", self.path, "--json", "warframe", "foundry"]
        with subprocess.Popen(cli + ["--watch"], stdout=subprocess.PIPE, bufsize=0) as watch:
            try:
                def report():
                    return json.loads(n.line(watch.stdout))
                self.assertFalse(report()["observed"])
                with subprocess.Popen([sys.executable, "-B", controller, "parent", companion, game, "stock"],
                                      env=env, stdin=subprocess.PIPE, stderr=subprocess.PIPE) as source:
                    try:
                        first = report()
                        self.assertEqual((first["covered"], first["revision"]), (0, 2))
                        source.stdin.write(b"x")
                        source.stdin.flush()
                        second = report()
                        self.assertEqual((second["covered"], second["revision"]), (1, 3))
                        self.server.send_signal(signal.SIGHUP)
                        self.assertEqual(n.line(self.server.stdout), b"replaced")
                        restored = report()
                        while not restored["observed"] or "offline_at_ms" in restored:
                            restored = report()
                        self.assertEqual(restored["covered"], 1)
                        self.assertGreaterEqual(restored["revision"], 2)
                        # The generic request deadline must not end a quiet lease.
                        self.assertFalse(select.select([watch.stdout], [], [], 11.5)[0])
                        state = json.loads(subprocess.check_output(cli, timeout=3))
                        self.assertEqual((state["observed"], state["covered"]), (True, 1))
                        self.assertNotIn("offline_at_ms", state)
                    finally:
                        source.terminate()
                        _, err = source.communicate(timeout=4)
                    self.assertNotIn(b"LastInventorySync", err)
                saved = report()
                self.assertEqual((saved["observed"], saved["covered"]), (True, 1))
                self.assertGreater(saved["offline_at_ms"], 0)
            finally:
                watch.terminate()
                watch.wait(timeout=3)


if __name__ == "__main__":
    unittest.main(argv=[__file__])
