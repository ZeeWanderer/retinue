"""Installed game inspection with relocated synthetic PE sections, no running game."""
import hashlib
import json
import os
from pathlib import Path
from struct import pack, pack_into
import subprocess
import sys
import tempfile
import unittest

from pe_fixture import image as mapped_image

hexbytes = bytes.fromhex


def image(code=0x1000, data=0x3000, *, zone=0xb8, duplicate=False, conflict=False,
          near=False, writable=True, rid=0x2234, tile=True, tree=0x710, local=0x5b0):
    raw = bytearray(0x1000)
    raw[:2] = b"MZ"
    pack_into("<I", raw, 0x3c, 0x80)
    pack_into("<4sHH12xH", raw, 0x80, b"PE\0\0", 0x8664, 2, 240)
    pack_into("<H18xIQ24xI", raw, 0x98, 0x20b, code, 0x140000000, data + 0x1000)
    pack_into("<I", raw, 0x98+4, 0x600)
    for n, (start, pos, flags) in enumerate([(code, 0x400, 0x60000020),
                                             (data, 0xa00, 0xc0000040 if writable else 0x40000040)]):
        pack_into("<IIII12xI", raw, 0x188 + 40*n + 8, 0x600, start, 0x600, pos, flags)

    def emit(at, *chunks):
        for chunk in chunks:
            if isinstance(chunk, str):
                chunk = hexbytes(chunk)
            if isinstance(chunk, int):
                chunk = pack("<i", chunk - code - at - 4)
            raw[0x400+at:0x400+at+len(chunk)] = chunk
            at += len(chunk)

    for offset in ([0x10, 0x60] if duplicate else [0x10]):
        emit(offset, "57 48 83 ec 40 48 8b f1 33 ed 48 39 2d", data + 0x48,
             "0f 85 16 01 00 00 b9 48 01 00 00 e8 00 00 00 00 48 8b f8")
    for at, resource in [(0x100, 0x1100), (0x180, rid)]:
        emit(at, "48 8b 8e 30 02 00 00 ba", pack("<I", resource), "48 81 c1 68 01 00 00 e8",
             code + 0x380, "85 c0 0f 85 33 00 00 00 48 8b 86 30 02 00 00 48 8b 88", pack("<I", zone))
    emit(0x200, "48 8b 88 30 02 00 00 48 8b 81 b8 00 00 00 48 85 c0",
         "0f 84 14 00 00 00" if near else "74 14", "80 78 14 00 75 05 80 b8 a0 03 00 00 00")
    emit(0x240, "48 8d 15", data + 0x100,
         "48 8d 4c 24 30 e8 00 00 00 00 8b 93 54 01 00 00 48 8b c8 e8 00 00 00 00")
    if tile:
        raw[0xb00:0xb18] = "Tile hash: \0".encode("utf-16le")
    emit(0x280, "48 8d 05", data + 0x200, "c3")
    raw[0xc00:0xc07] = b"Player\0"
    emit(0x300, "84 db 74 30 49 8b 87 a8 05 00 00 4c 8d 4d 20 4c 89 4d 28 "
         "48 8d 4d 30 48 89 4d 38 48 8d 55 40 48 89 55 48 48 8b 70 50 48 8b 58 48")
    # A separate method walks local entities and looks up their Player component.
    pack_into("<I", raw, 0x98+108, 4)
    pack_into("<II", raw, 0x98+136, data+0x400, 12)
    pack_into("<III", raw, 0xe00, code+0x340, code+0x380, data+0x300)
    raw[0xd00] = 1
    emit(0x340, "4c 8b a7", pack("<I", local+8), "48 8b b7", pack("<I", local),
         "49 3b f4 0f 84", code+0x37f, "4c 8d 2d", data+0x200,
         "48 8b 2e 48 8b 4d 08 4c 89 6c 24 60 48 8b 45 10 4c 8b 34 c8 "
         "48 83 c6 08 49 3b f4 0f 85", code+0x35e, "c3")
    emit(0x3a0, "81 79 08 fb d6 a0 dd 75 0f 48 8b 9a b0 01 00 00 8b 8b d8 3c 00 00 eb 08 "
         "c7 44 24 30 00 00 00 00 c3")
    if conflict:
        emit(0x400, "48 c1 e9 20 49 d3 e0 49 03 d0 48 f7 da f0 48 01 15 00 00 00 00 "
             "4d 2b c8 49 8b c9 e8 00 00 00 00 84 db 0f 84 44 00 00 00 49 8b 87 b8 05 00 00")
    emit(0x480, "48 8b 86 10 07 00 00 48 8b 18 48 3b d8 0f 84", code + (0x5a0 if near else 0x568),
         "66 90 48 8b", "53 28 f6 82" if near else "7b 28 f6 87", "9c 00 00 00 01 75 30 81",
         "ba" if near else "bf", "98 00 00 00 00 00 00 40 73 22 f6", "82" if near else "87", "9d 00 00 00 04")
    emit(0x500, "48 8b 87", pack("<I", tree), "48 8b 18 48 3b d8 0f 84 93 00 00 00 "
         "0f 1f 80 00 00 00 00 48 8b 73 28 f6 86 9c 00 00 00 01 75 20 48 8b ce e8 00 00 00 00 84 c0")
    return raw


class Compatibility(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.env = dict(os.environ, HOME=tmp.name, XDG_STATE_HOME=tmp.name + "/state",
                        XDG_CACHE_HOME=tmp.name + "/cache")
        self.exe = self.home / "PathOfExileSteam.exe"

    def invoke(self, *args, status=0):
        p = subprocess.run([binary, *args], capture_output=True, env=self.env, timeout=4)
        self.assertEqual(p.returncode, status, p.stderr)
        if status:
            self.assertFalse(p.stdout)
            return p.stderr
        return json.loads(p.stdout)

    def report(self, *args):
        return self.invoke("compatibility", "poe2", *args)

    def test_analyzer_identity_and_streamed_hash(self):
        notes = subprocess.check_output(["readelf", "-n", binary], text=True,
                                        env=dict(self.env, LC_ALL="C"))
        expected = next(line.split("Build ID: ")[1].strip() for line in notes.splitlines() if "Build ID: " in line)
        raw = image() + bytes(range(256)) * 512 + b"tail"
        self.exe.write_bytes(raw)
        report = self.report("--hint", self.exe)
        self.assertEqual(report["analyzer_build_id"], expected)
        self.assertEqual(report["sha256"], hashlib.sha256(raw).hexdigest())

    def test_relocation(self):
        for code, data, near in [(0x1000, 0x3000, False), (0x5000, 0xc000, True)]:
            raw = image(code, data, near=near)
            self.exe.write_bytes(raw)
            actual = self.invoke("poe2", "adapter", "--exe", self.exe)
            self.assertEqual(actual["image_sha256"], hashlib.sha256(raw).hexdigest())
            self.assertEqual(actual["root_rva"], data + 0x48)
            self.assertEqual(actual["ingame_data_offset"], 0x230)
            self.assertEqual(actual["component_getters"], {str(code + 0x280): "Player"})
            self.assertEqual(actual["area"]["Ok"], dict(zone=0xb8, change_key=0x154))
            self.assertEqual(actual["local_entities_offset"]["Ok"], 0x5b0)
            self.assertEqual(actual["entities"]["Ok"], dict(tree_offset=0x710, id_offset=0x98))
            self.assertIn("Err", actual["panels"])
        self.exe.write_bytes(image(tree=0x738))
        self.assertIn("Err", self.invoke("poe2", "adapter", "--exe", self.exe)["entities"])

    def test_entity_evidence_ignores_only_padding(self):
        for padding, expected in [(b"\x90\x90", "Ok"), (b"\x31\xdb", "Err")]:
            raw = image()
            at = 0x400 + 0x480 + 19
            self.assertEqual(raw[at:at+2], b"\x66\x90")
            raw[at:at+2] = padding
            self.exe.write_bytes(raw)
            self.assertIn(expected, self.invoke("poe2", "adapter", "--exe", self.exe)["entities"])
        raw = image()
        # The second test uses a different pointer despite matching field offsets.
        raw[at+2+4+1] = 0x82
        self.exe.write_bytes(raw)
        self.assertIn("Err", self.invoke("poe2", "adapter", "--exe", self.exe)["entities"])

    def test_ambiguous_or_missing_root(self):
        for raw in [image(duplicate=True), image(zone=0xd0), image(writable=False),
                    image(rid=0x1100), image()[:-1], b"MZ", image(data=0x1100)]:
            self.exe.write_bytes(raw)
            report = self.report("--exe", self.exe)
            self.assertEqual([(r["id"], r["state"]) for r in report["checks"]], [("root", "failed")])
            self.assertFalse(report["cached"])
            self.invoke("poe2", "adapter", "--exe", self.exe, status=1)
        self.assertFalse((self.home / "cache").exists())

    def test_independent_checks(self):
        for conflict in [True, False]:
            self.exe.write_bytes(image(conflict=conflict, tile=conflict))
            report = self.report("--hint", self.exe)
            self.assertEqual(report["source"], "metadata")
            self.assertFalse(report["cached"])
            rows = {r["id"]: r["state"] for r in report["checks"]}
            self.assertEqual(rows["root"], "verified")
            self.assertEqual(rows["area"], "verified" if conflict else "failed")
            self.assertEqual(rows["server"], "failed" if conflict else "verified")
            self.assertEqual(rows["local"], "verified")
            self.assertEqual(rows["experience"], "blocked")
        self.assertFalse((self.home / "cache").exists())

    def test_discovery(self):
        self.assertEqual(self.report()["status"], "not_found")
        root = self.home / ".steam/steam/steamapps"
        game = root / "common/Test"
        game.mkdir(parents=True)
        (root / "appmanifest_2694490.acf").write_text('"AppState" { "installdir" "Test" }')
        self.exe.write_bytes(image())
        (game / self.exe.name).symlink_to(self.exe)
        (game / "PathOfExile.exe").symlink_to(self.exe)
        self.assertEqual(self.report()["source"], "steam")
        second = self.home / "second/steamapps"
        (second / "common/Test").mkdir(parents=True)
        (second / "appmanifest_2694490.acf").write_text('"AppState" { "installdir" "Test" }')
        (root / "libraryfolders.vdf").write_text('"libraryfolders" { "1" { "path" "' + str(second.parent) + '" } }')
        other = second / "common/Test" / self.exe.name
        other.write_bytes(image())
        self.assertIn("multiple", self.report()["reason"])
        remembered = self.home / "state/retinue/games/poe2/last-executable"
        remembered.parent.mkdir(parents=True)
        remembered.write_text(str(other))
        self.assertEqual(self.report("--hint", self.exe)["executable"], str(other))
        self.assertEqual(self.report()["source"], "remembered")
        self.assertEqual(self.report("--exe", self.exe)["source"], "explicit")
        remembered.write_bytes(os.fsencode(other) + b"\0bad")
        self.assertEqual(self.report("--hint", self.exe)["source"], "metadata")
        remembered.unlink()
        os.mkfifo(remembered)
        self.assertEqual(self.report()["status"], "not_found")

    def test_io_and_usage(self):
        self.exe.touch()
        self.invoke("compatibility", "poe2", "--exe", self.exe, status=1)
        with self.exe.open("wb") as handle:
            handle.truncate(257 << 20)
        self.invoke("compatibility", "poe2", "--exe", self.exe, status=1)
        self.invoke("compatibility", "poe2", "--exe", self.home, status=1)
        self.invoke("compatibility", "poe2", "--exe", self.exe, "--hint", self.exe, status=2)
        self.invoke("compatibility", "unknown", status=2)

    def test_warframe_adapter(self):
        records = self.invoke("warframe", "adapter", "--list")
        self.assertIn("scaleform", records[0]["domains"])
        self.exe.write_bytes(image())
        self.invoke("warframe", "adapter", "--list", "--exe", self.exe, status=2)
        data = self.invoke("warframe", "adapter", "--exe", self.exe)
        for key in ("account", "http", "inventory", "metadata", "scaleform", "scaleform_geometry"):
            self.assertEqual(data[key]["status"], "unavailable")
            self.assertTrue(data[key]["reason"])
        check = self.invoke("compatibility", "warframe", "--exe", self.exe)
        rows = {r["id"]: r["state"] for r in check["checks"]}
        self.assertEqual(rows["inventory"], "failed")
        self.assertEqual(rows["resources_layout"], "blocked")
        self.assertEqual(rows["geometry"], "blocked")
        self.assertEqual(rows["resources"], "unknown")

    def test_warframe_registry_search_in_chained_fragment(self):
        data = mapped_image((0x1200, 0x1208), (0x1208, 0x1240))
        pack_into("<32s", data, 0x2000, b"Setting gGameRules\n")
        pack_into("<I", data, 0x2e08, 0x2d00)
        pack_into("<I", data, 0x2e14, 0x2d10)
        pack_into("<I", data, 0x2d00, 1)
        pack_into("<IIII", data, 0x2d10, 0x21, 0x1200, 0x1208, 0x2d00)
        setting = hexbytes("48 8d 15") + pack("<i", 0x2000-0x1007)
        setting += hexbytes("48 8b c8 e8 00 00 00 00 e8") + pack("<i", 0x1100-0x1014)
        setting += hexbytes("41 b8 34 12 00 00 48 8b c8 e8") + pack("<i", 0x1200-0x1022)
        data[0x1000:0x1000+len(setting)] = setting
        data[0x1100:0x110c] = hexbytes("48 8d 05") + pack("<i", 0x3000-0x1107) + hexbytes("48 83 c4 28 c3")
        search = hexbytes("48 8b d9 85 d2 75 01 c3 4c 8d b3 58 01 00 00 4d 8b 16 90 45 8b 46 08 "
                          "49 8b da 4f 8d 0c 10 49 c1 e8 04 4d 85 c0 74 01 90 49 3b d9 74 02 3b 3b c3")
        data[0x1200:0x1240] = search.ljust(64, b"\x90")

        def reason():
            self.exe.write_bytes(data)
            return self.invoke("warframe", "adapter", "--exe", self.exe)["account"]["reason"]

        # A valid registry lets account resolution proceed to the next independent check.
        self.assertIn("missing profile selector", reason())
        data[0x2d10] = 1  # Adjacent routine, not part of the lookup.
        self.assertIn("missing registry vector", reason())
        data[0x2d10] = 0x21
        data[0x1200 + search.index(hexbytes("49 c1 e8")) + 3] = 3
        self.assertIn("missing registry vector", reason())

    def test_warframe_http_field_ownership(self):
        data = image()
        # Function directory and one response handler in the code section.
        pack_into("<I", data, 0x98+108, 4)
        pack_into("<II", data, 0x98+136, 0x3400, 12)
        pack_into("<III", data, 0xe00, 0x1100, 0x1200, 0x3300)
        manager = hexbytes("48 8b d9 48 8b 0d") + pack("<i", 0x3040-0x100a)
        manager += hexbytes("48 85 c9 74 19 48 8b d3 e8") + pack("<i", 0x1100-0x1017)
        data[0x400:0x400+len(manager)] = manager
        code = hexbytes("4c 8b e9 4d 8b 8d 30 00 00 00 90 4d 8b 8d b8 00 00 00 4d 85 c9 0f 84 32 00 00 00 "
                        "4d 8b 85 b0 00 00 00 49 8b 85 a8 00 00 00 49 8b c8 49 8b bd a0 00 00 00 "
                        "48 ff c8 48 d1 e9 48 23 c8 49 8b c0 83 e0 01 48 8b 3c cf 48 8b 3c c7 "
                        "49 8d 41 ff 49 89 85 b8 00 00 00 48 85 c0 75 05 45 33 c0 eb 03 49 ff c0 "
                        "48 8b cb 4d 89 85 b0 00 00 00 e8 01 00 00 00 49 8d 8d 40 00 00 00 e8 "
                        "40 00 00 00 4c 8d 67 20")
        data[0x500:0x600] = b"\x90"*256
        data[0x500:0x500+len(code)] = code
        pack_into("<i", data, 0x517, 0x11d0-0x111b)  # Empty queue skips the callback.
        callback = hexbytes("49 8b 44 24 58 4d 8d 44 24 40 41 0f b6 54 24 08 49 8d 4c 24 58 ff 50 10")
        data[0x5b0:0x5b0+len(callback)] = callback

        def check():
            self.exe.write_bytes(data)
            return self.invoke("warframe", "adapter", "--exe", self.exe)["http"]

        self.assertEqual(check()["bindings"]["response"], dict(queue_table=160, item_base=32, body=64))
        # An unrelated second manager call is not evidence for a second handler.
        data[0x430:0x430+len(manager)] = manager
        self.assertEqual(check()["status"], "available")
        data[0x430:0x430+len(manager)] = bytes(len(manager))
        # Change the block register without changing the queue schema.
        moved = (code.replace(hexbytes("49 8b bd"), hexbytes("49 8b b5"))
                 .replace(hexbytes("48 8b 3c cf 48 8b 3c c7"), hexbytes("48 8b 34 ce 48 8b 34 c6"))
                 .replace(hexbytes("4c 8d 67"), hexbytes("4c 8d 66")))
        data[0x500:0x500+len(moved)] = moved
        pack_into("<i", data, 0x517, 0x11d0-0x111b)
        self.assertEqual(check()["status"], "available")
        data[0x590:0x593] = hexbytes("45 31 e4")  # r12d no longer denotes the item.
        self.assertEqual(check()["status"], "unavailable")
        data[0x590:0x593] = b"\x90"*3
        data[0x5b0+8] = 0x25  # The payload address uses a different receiver.
        self.assertEqual(check()["status"], "unavailable")
        data[0x5b0:0x5b0+len(callback)] = callback
        # A valid instruction boundary is not enough: empty must bypass the callback.
        pack_into("<i", data, 0x517, 0x11b0-0x111b)
        self.assertEqual(check()["status"], "unavailable")
        pack_into("<i", data, 0x517, 0x11b1-0x111b)
        self.assertEqual(check()["status"], "unavailable")
        padded = moved.replace(hexbytes("48 d1 e9"), hexbytes("90 48 d1 e9"))
        data[0x500:0x500+len(padded)] = padded
        data[0x5b0:0x5b0+len(callback)+1] = callback[:5] + b"\x90" + callback[5:]
        pack_into("<i", data, 0x517, 0x11d0-0x111b)
        self.assertEqual(check()["status"], "available")
        data[0x50e] = 0xb0
        self.assertEqual(check()["status"], "unavailable")
        data[0x50e] = 0xb8
        pack_into("<I", data, 0xe04, 0x11b0)
        self.assertEqual(check()["status"], "unavailable")

    def test_local_vector_and_gold_have_independent_consumers(self):
        def layout(raw):
            self.exe.write_bytes(raw)
            return self.invoke("poe2", "adapter", "--exe", self.exe)

        moved = layout(image(local=0x650))
        self.assertEqual(moved["local_entities_offset"], {"Ok": 0x650})
        self.assertEqual(moved["gold"]["Ok"], dict(server_offset=0x5a8, data_offset=0x1b0, value_offset=0x3cd8))
        self.assertIn("Err", layout(image(local=0x5a8))["local_entities_offset"])
        for at, wrong in [(0xc00, ord("X")), (0x740+53,16), (0x740+45,24), (0x740+39,0x64)]:
            raw = image()
            raw[at] = wrong
            answer = layout(raw)
            self.assertIn("Err", answer["local_entities_offset"])
            self.assertIn("Ok", answer["gold"])
        for at, wrong in [(8,0x0e), (17,0x88)]:
            raw = image()
            raw[0x7a0+at] = wrong
            answer = layout(raw)
            self.assertIn("Err", answer["gold"])
            self.assertIn("Ok", answer["local_entities_offset"])

    def test_package_changes_without_executable_update(self):
        exe = self.home / "Warframe.x64.exe"
        exe.write_bytes(image())
        root = self.home / "Cache.Windows"
        root.mkdir()

        def row(offset, parent, name, size=0):
            return pack("<q8xii4xi64s", offset, size, size, parent, name)

        def states(timeline):
            body = bytes(5) + timeline
            movie = b"FWS\x0a" + pack("<I", len(body) + 8) + body
            toc = bytes(8) + row(-1, 0, b"Lotus") + row(-1, 1, b"Interface")
            toc += row(0, 2, b"SharedLibraryAS3_l.swf", len(movie))
            (root / "B.Misc.toc").write_bytes(toc)
            (root / "B.Misc.cache").write_bytes(movie)
            report = self.invoke("compatibility", "warframe", "--hint", exe)
            return {r["id"]: r["state"] for r in report["checks"]}

        self.assertEqual(states(pack("<H", 64))["shared"], "verified")
        self.assertEqual(states(b"\0\0")["relic_rewards"], "blocked")
        # A sprite must have its own End; outer ShowFrame is not sufficient.
        sprite = pack("<HHHHH", 39 * 64 + 6, 1, 1, 64, 0)
        self.assertEqual(states(sprite)["shared"], "unknown")
        self.assertEqual(states(pack("<HI", 63, 0xffffffff))["shared"], "unknown")


if __name__ == "__main__":
    binary = Path(sys.argv.pop(1)).resolve()
    unittest.main()
