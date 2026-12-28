"""Equipment inspection against a controlled child and its sparse recording."""
import ctypes
import json
import mmap
import os
from pathlib import Path
from struct import pack, pack_into
import subprocess
import sys
import tempfile
import unittest

from pe_fixture import image


def executable(shift, delta, fault):
    data = image((0x1000+shift, 0x1100+shift), (0x1600+shift, 0x1640+shift))

    def put(at, fmt, *values):
        pack_into("<"+fmt, data, at, *values)

    def code(at, *parts):
        at += shift
        for part in parts:
            if isinstance(part, str):
                part = bytes.fromhex(part)
            elif isinstance(part, int):
                part = pack("<i", part-at-4)
            data[at:at+len(part)] = part
            at += len(part)

    put(0x2000, "64s32s32s", b"AddAttachedUpgradesToWeapon: ", b"LotusWeapon", b"/Lotus/Types/Game/")
    if fault != "unowned":
        put(0x2e08, "I", 0x2d00)
        put(0x2d00, "I", 1)  # Version 1 unwind metadata, no chained parent.
    slot = 0x80+shift//8
    code(0x1000, bytes([0x90])*0x100)
    code(0x1000, "48 8d 15", 0x2000)
    table, receiver = ("49 8b 06", "49 8b ce") if fault == "renamed" else ("49 8b 07", "49 8b cf")
    code(0x1020, table, receiver, "ff 90", pack("<I", slot), "48 85 c0 74 25 90",
         table, "48 8b d3", "49 8b ce" if fault == "receiver" else receiver, "ff 90", pack("<I", slot+16),
         "90", table, receiver, "48 ff c3 ff 90", pack("<I", slot+(8 if fault == "slot" else 0)),
         "48 3b d8 72", "df" if fault == "back-edge" else "dc")
    if fault == "duplicate-loop":
        code(0x1080, data[0x1020+shift:0x1056+shift])
    vector = 0x180+delta
    count = b"\x8b\x81"+pack("<I", vector+8)+b"\x48\xc1\xe8"+bytes([5 if delta else 4])
    code(0x1200, count, "c3")
    code(0x1240, count, "48 3b d0 72 03 33 c0 c3 48 8b 81", pack("<I", vector+(8 if fault == "offset" else 0)),
         "48 c1 e2 02 48 8b 44 d0 08 48 8b 40 08 c3" if delta else "48 03 d2 48 8b 04 d0 48 8b 00 c3")
    code(0x1300, "44 8b 01 48 8b da 48 8b 05", 0x3000+shift,
         "41 0f b7 c8 48 03 c9 49 c1 e8 10 48 8b 0c c8 49 03 c8 48 89 0a")
    code(0x1400, "48 8d 15", 0x2040, "48 8d 4c 24 50 e8 00 00 00 00 48 8d 15", 0x2060,
         "48 8d 4c 24 58 8b 18 e8 00 00 00 00 44 8b c3 8b 10 48 8d 0d", 0x3100+shift,
         "c6 44 24 20 00 e8", 0x1600+shift)
    if fault in ("frame", "alias"):
        data[0x140b+shift] = 0x60
        data[0x141c+shift] = 0x60 if fault == "alias" else 0x68
    code(0x1600, "33 d2 89 47 2c 48 8d 05 00 00 00 00 89 57 0c 48 89 57 10 89 57 24 48 89 77 18 48 8b 74 24 48 c3")
    code(0x1700, "33 d2 48 8d 05 00 00 00 00 48 89 01 48 8d 05", 0x3c00,
         "48 89 41 10 48 8b c1 48 89 51 08 ff 05", 0x3c08,
         "c7 41 18 ff ff ff ff 89 51 1c 80 61 20 e0 88 51 21 c7 41 22 01 00 00 00 c3")
    code(0x1800, "48 8b 41 10 48 85 c0 74 0e 8b 00 89 02 8b 41 2c 89 42 04 48 8b c2 c3 89 02 8b 41 2c 89 42 04 48 8b c2 c3")
    for offset in [0x1604, 0x1612, 0x1619, 0x1716, 0x171d, 0x1803, 0x180f, 0x181b]:
        data[offset+shift] += delta
    if fault == "name-branch":
        data[0x1808+shift] += 2  # Skip the prefix write in the no-prefix arm.
    if fault == "name-padding":
        split = 0x1817+shift
        data[split+1:split+13] = data[split:split+12]
        data[split] = 0x90
        data[0x1808+shift] += 1
    return data


def child(path, shift, delta, fault):
    with open(path, "rb") as f:
        image = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_COPY)
    h = bytearray(0x8000)
    base = ctypes.addressof(ctypes.c_char.from_buffer(image))
    heap = ctypes.addressof(ctypes.c_char.from_buffer(h))
    vtable = 0x2200+shift
    pack_into("<Q", image, vtable, base+0x1200+shift)
    pack_into("<Q8xQ", image, vtable+0x80+shift//8, base+0x1200+shift, base+0x1240+shift)
    pack_into("<Q", image, 0x3000+shift, heap+0x6800)
    pack_into("<Q", h, 0x6800, heap+0x7000)
    if fault == "code":
        image[0x1200+shift] ^= 1
    stride, offset = (32, 8) if delta else (16, 0)
    for i, name in enumerate([b"/Lotus/Weapons/Test", b"/Lotus/Upgrades/Skin", b"/Lotus/Upgrades/Mod"]):
        item, descriptor, holder = 0x1000+0x400*i, 0x6000+0x100*i, 0x5000+0x20*i
        pack_into("<Q", h, item, base+vtable)
        pack_into("<QQ", h, item+8+delta, heap+descriptor, heap+holder)
        pack_into("<Q", h, holder+offset, heap+item)
        pack_into("<I", h, descriptor+44+delta, (i+1)<<24)
        pack_into("<64s", h, 0x7100+0x100*i, name)
        if i:
            pack_into("<Q", h, 0x3000+(i-1)*stride+offset, heap+holder)
    pack_into("<Q", h, 0x6018+delta, heap+0x6000 if fault == "cycle" else base+0x3100+shift)
    if fault == "backlink":
        pack_into("<Q", h, 0x1410+delta, heap+0x5040)
    used = {"empty": 0, "oversized": 129, "": 2}.get(fault, 2)*stride
    pack_into("<QII", h, 0x1180+delta, heap+0x3000, used, used)
    print(hex(heap+0x1000), flush=True)
    sys.stdin.read()


def parent(binary, path, save, *args):
    # The inspector is the child's parent even when ptrace_scope=1.
    p = subprocess.Popen([path, "-B", __file__, "child", path, *args], executable=sys.executable,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    root = p.stdout.readline().decode().strip()
    os.set_inheritable(p.stdin.fileno(), True)
    os.execv(binary, [binary, "game", "equipment", "--pid", str(p.pid), "--weapon", root, "--save", save])


class Weapon(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.exe = self.home/"Warframe.x64.exe"
        self.saved = self.home/"capture"

    def invoke(self, *args, status=0):
        p = subprocess.run(args, capture_output=True, timeout=6)
        self.assertEqual(p.returncode, status, p.stderr)
        if status:
            self.assertFalse(p.stdout)
            return p.stderr
        return json.loads(p.stdout)["equipment"]

    def live(self, shift=0, delta=0, fault="", status=0):
        self.exe.write_bytes(executable(shift, delta, fault))
        return self.invoke(sys.executable, "-B", __file__, "parent", binary, self.exe, self.saved,
                           str(shift), str(delta), fault, status=status)

    def test_relocated_and_replay(self):
        for shift, delta in [(0, 0), (0x100, 0x20)]:
            self.saved = self.home/str(shift)
            result = self.live(shift, delta)
            self.assertEqual(result["vector"]["count"], 2)
            self.assertEqual(result["bindings"]["layout"]["count_slot"], 0x80+shift//8)
            self.assertEqual(result["bindings"]["accessors"]["stride"], 32 if delta else 16)
            self.assertEqual(result["bindings"]["accessors"]["vector_offset"], 0x180+delta)
            self.assertEqual([x["path"] for x in result["attached_upgrades"]],
                             ["/Lotus/Upgrades/Skin", "/Lotus/Upgrades/Mod"])
            self.assertEqual(result["raw_rank"]["status"], "unavailable")
            weapon = result["weapon"]["address"]
            manifest = json.loads((self.saved/"memory.json").read_bytes())
            self.assertEqual(manifest["roots"], [weapon])
            self.assertLess(manifest["bytes"], 2048)
            command = [binary, "warframe", "equipment", "--weapon", str(weapon), "--capture", self.saved]
            replay = self.invoke(*command)
            self.assertEqual(replay.pop("consistency"), "recorded bytes; not an atomic snapshot")
            result.pop("consistency")
            self.assertEqual(replay, result)
            self.assertIn(b"new directory", self.invoke(*command, "--save", self.saved, status=1))
            manifest["blocks"].pop()
            (self.saved/"memory.json").write_text(json.dumps(manifest))
            self.invoke(*command, status=1)
            self.exe.write_bytes(bytes(len(self.exe.read_bytes())))
            self.assertIn(b"identity", self.invoke(*command, status=1))

    def test_inconsistent_evidence(self):
        for fault, reason in [("slot", b"slots disagree"), ("offset", b"vector layout"),
                              ("code", b"differs"), ("cycle", b"ancestry"),
                              ("backlink", b"backlink"), ("oversized", b"collection")]:
            with self.subTest(fault=fault):
                self.assertIn(reason, self.live(fault=fault, status=1))
                self.assertFalse(self.saved.exists())
        self.assertEqual(self.live(fault="empty")["attached_upgrades"], [])

    def test_file_slots_are_not_live_method_validation(self):
        for fault, expected in [("renamed", "verified"), ("offset", "verified"), ("receiver", "failed"),
                                ("frame", "verified"), ("alias", "failed"),
                                ("name-padding", "verified"), ("name-branch", "failed"),
                                ("slot", "failed"), ("back-edge", "failed"), ("unowned", "failed"),
                                ("duplicate-loop", "failed")]:
            with self.subTest(fault=fault):
                self.exe.write_bytes(executable(0x100, 8, fault))
                raw = subprocess.check_output([binary, "compatibility", "warframe", "--exe", self.exe], timeout=6)
                rows = {r["id"]: r["state"] for r in json.loads(raw)["checks"]}
                self.assertEqual(rows["weapon"], expected)
                self.assertEqual(rows["combat"], "failed")

    def test_usage(self):
        for args in [[], ["--weapon", "3"], ["--weapon", "0x1000", "--pid", "5", "--capture", self.home]]:
            self.invoke(binary, "warframe", "equipment", *args, status=2)


if __name__ == "__main__":
    mode = sys.argv.pop(1)
    if mode == "child":
        child(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
    elif mode == "parent":
        parent(*sys.argv[1:])
    else:
        binary = Path(mode).resolve()
        unittest.main()
