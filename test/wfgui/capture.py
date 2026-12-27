"""Use the same accepted placement for hover, animation, cropping and geometry reports."""
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

gui = Path(sys.argv.pop()).resolve()


class Capture(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.home = root = Path(directory.name)
        self.env = dict(os.environ, HOME=str(root), XDG_CONFIG_HOME=str(root / "config"),
                        XDG_CACHE_HOME=str(root / "cache"),
                        RETINUE_SERVICE_SOCKET=str(root / "absent"))
        self.env.pop("WAYLAND_DISPLAY", None)

    def capture(self, *options, page="foundry", scale=120, size="1600x950", success=True):
        png = self.home / "image.png"
        report = self.home / "layout.json"
        for path in (png, report):
            path.unlink(missing_ok=True)
        result = subprocess.run([gui, "--preview", png, "--report", report, "--page", page,
                                 "--scale", str(scale), "--size", size, *options],
                                env=self.env, capture_output=True, text=True, timeout=6)
        self.assertFalse((self.home / "config").exists())
        if not success:
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(png.exists())
            return
        self.assertEqual(result.returncode, 0, result.stderr)
        self.frame = png.read_bytes()
        self.assertEqual(self.frame[:8], b"\x89PNG\r\n\x1a\n")
        self.report = json.loads(report.read_bytes())
        r = self.report["crop"]
        dims = tuple(math.ceil(r[p] + r[s]) - math.floor(r[p]) for p, s in (("x", "width"), ("y", "height")))
        self.assertEqual(struct.unpack(">II", self.frame[16:24]), dims)
        rows = self.report["regions"]
        by_name = {row["target"]: row for row in rows}
        self.assertEqual(len(rows), len(by_name))
        return by_name

    def test_scrolled_crop_is_clipped_and_scaled_once(self):
        rows = self.capture("--scroll", "178", "--target", "page.card#0")
        self.assertEqual(self.report["scale"], 1.2)
        self.assertAlmostEqual(self.report["offset"], 178 * 1.2)
        self.assertGreater(self.report["first"], 0)
        self.assertEqual(len([r for r in rows if r.startswith("page.card#")]), self.report["end"] - self.report["first"])
        grid = rows["page.grid#0"]["visible"]
        card = rows["page.card#0"]
        self.assertEqual(card["visible"], self.report["crop"])
        self.assertLess(card["visible"]["height"], card["bounds"]["height"])
        self.assertAlmostEqual(grid["y"], card["visible"]["y"])

    def test_storage_actions_are_separate_and_previews_do_not_fill_the_cache(self):
        rows = self.capture(page="settings")
        originals = rows["settings.clearImages#0"]["visible"]
        thumbs = rows["settings.clearThumbnails#0"]["visible"]
        self.assertGreater(originals["height"], 0)
        self.assertGreater(thumbs["height"], 0)
        self.assertLessEqual(originals["y"] + originals["height"], thumbs["y"])
        self.assertFalse((self.home / "cache" / "retinue").exists())

    def test_context_menu_hover_and_confirmation(self):
        for page, target in (("foundry:part", "page.menu"), ("foundry:filters", "page.filters"),
                             ("mastery:menu", "page.menu"), ("inventory:menu", "page.menu"),
                             ("relics:menu", "page.menu"), ("mastery:filters", "page.filters"),
                             ("inventory:filters", "page.filters"), ("settings:confirm", "settings.confirm"),
                             ("builds:card", "build.preview")):
            with self.subTest(page=page):
                rows = self.capture("--target", target, page=page)
                self.assertEqual(self.report["crop"], rows[target + "#0"]["visible"])
        self.capture("--target", "rail.alerts")
        before = self.frame
        self.capture("--target", "rail.alerts", "--hover", "rail.alerts")
        self.assertNotEqual(self.frame, before)

    def test_mod_frame_grows_for_copy_without_moving_other_slots(self):
        for scale in (100, 120):
            def view(i, elapsed=240):
                return self.capture("--hover", f"build.slot#{i}", "--at-ms", str(elapsed),
                                    "--target", "build.preview", page="builds:card", scale=scale)

            regular = view(0)
            long = view(2)
            title = "build.preview#0"
            self.assertGreater(long[title]["bounds"]["height"], regular[title]["bounds"]["height"])
            self.assertEqual(long["build.slot#1"]["bounds"], regular["build.slot#1"]["bounds"])
            middle = view(0, 80)
            self.assertLess(middle[title]["bounds"]["height"], regular[title]["bounds"]["height"])
            self.assertGreater(middle[title]["bounds"]["height"], middle["build.slot#0"]["bounds"]["height"])

    def test_market_draft_selection_and_scroll(self):
        self.capture("--select", "1", "--target", "market.editor", page="market:edit")
        unranked = self.frame
        self.capture("--select", "2", "--target", "market.editor", page="market:edit")
        self.assertNotEqual(unranked, self.frame)
        self.capture("--select", "Serration", page="market:edit", success=False)
        self.capture("--select", "Lith A1 Relic", "--target", "market.editor", page="market:remove")
        self.capture("--select", "1", page="market", success=False)
        self.capture("--market-item", "serration", success=False)
        self.capture("--target", "center-rail", page="settings", size="900x560", scale=175)
        first = self.frame
        self.capture("--target", "center-rail", "--scroll", "120", page="settings", size="900x560", scale=175)
        self.assertNotEqual(first, self.frame)

    def test_named_transition_keeps_the_intermediate_geometry(self):
        for action, target, extra in (("left", "left-rail", []), ("right", "center-rail", []),
                                      ("search", "page.search", []),
                                      ("category", "page.category#1", ["--category", "1"])):
            with self.subTest(action=action):
                widths = []
                for t in ("0", "85", "275"):
                    self.capture("--animate", action, "--target", target, "--at-ms", t, *extra)
                    widths.append(self.report["crop"]["width"])
                a, b, c = widths
                self.assertTrue(min(a, c) < b < max(a, c), widths)

    def test_sidebar_reveals_captions_without_rewrapping_the_text(self):
        def captions(*options):
            rows = self.capture("--target", "left-rail", *options, size="1240x830")
            return {key: row["bounds"]["height"] for key, row in rows.items()
                    if key.startswith("sidebar.caption#")}

        visible = captions()
        self.assertEqual(len(visible), 7)
        self.assertLess(max(visible.values()), 48)
        for start in ([], ["--collapse", "left"]):
            with self.subTest(start=start):
                self.assertEqual(visible, captions(*start, "--animate", "left", "--at-ms", "85"))
        self.assertFalse(captions("--animate", "left", "--at-ms", "190"))

    def test_rail_reflow_keeps_the_grid_edge_and_never_crosses_rows(self):
        # The smaller size crosses a column threshold; the larger keeps three.
        for size in ("1600x950", "1850x950"):
            for initial in ([], ["--collapse", "left"]):
                with self.subTest(size=size, initial=initial):
                    edges = []
                    for at in ("0", "45", "85", "125", "170"):
                        rows = self.capture(*initial, "--animate", "left", "--at-ms", at, size=size)
                        cards = [v for k, v in rows.items() if k.startswith("page.card#")]
                        self.assertEqual(len(cards), self.report["end"] - self.report["first"])
                        grid = rows["page.grid#0"]["bounds"]
                        edges.append(grid["x"] + grid["width"])
                        previous = None
                        for card in cards:
                            box = card["bounds"]
                            self.assertAlmostEqual(box["width"], card["visible"]["width"])
                            if previous:
                                if abs(box["y"] - previous["y"]) < .01:
                                    self.assertGreater(box["x"], previous["x"] + previous["width"])
                                else:
                                    self.assertGreater(box["y"], previous["y"] + previous["height"])
                            previous = box
                        last = max(v["visible"]["x"] + v["visible"]["width"] for v in cards)
                        self.assertAlmostEqual(edges[-1] - last, 11 * self.report["scale"])
                    self.assertAlmostEqual(min(edges), max(edges))

    def test_toolbar_shares_the_row_when_search_can_shrink(self):
        for width, wrapped in ((1380, True), (1400, False), (1440, False), (1550, False)):
            top = []
            for at in ("0", "90", "220"):
                rows = self.capture("--animate", "search", "--at-ms", at, size=f"{width}x950")
                tab = rows["page.category#7"]["visible"]
                search = rows["page.search#0"]["visible"]
                self.assertEqual(search["y"] >= tab["y"] + tab["height"], wrapped)
                if not wrapped:
                    self.assertGreater(search["x"], tab["x"] + tab["width"])
                    if at == "220":
                        self.assertGreaterEqual(search["width"], 132 * self.report["scale"])
                        self.assertLessEqual(search["x"] + search["width"], rows["page.filter#0"]["visible"]["x"])
                top.append(rows["page.grid#0"]["bounds"]["y"])
            self.assertAlmostEqual(min(top), max(top))
        widths = []
        for term in ("a", "a long search term that requires the extra room"):
            rows = self.capture("--search", term, size="1850x950")
            widths.append(rows["page.search#0"]["visible"]["width"])
        self.assertGreater(widths[1], widths[0])

    def test_filters_and_invalid_targets(self):
        rows = self.capture("--search", "Banshee", "--collapse", "both")
        self.assertIn("page.card#0", rows)
        self.assertNotIn("page.card#1", rows)
        self.assertNotIn("right-rail#0", rows)
        self.assertNotIn("Banshee", json.dumps(self.report))
        self.capture("--target", "page.part#99999", success=False)
        self.capture("--target", "right-rail", "--collapse", "right", success=False)
        self.capture("--category", "8", success=False)
        self.capture("--scroll", "-1", success=False)
        self.capture("--animate", "category", "--category", "1", "--from-category", "1", success=False)
        self.capture("--search", "unavailable", page="settings", success=False)
        self.capture("--animate", "left", size="800x540", success=False)


if __name__ == "__main__":
    unittest.main()
