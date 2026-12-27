"""PoE2 observations against a controlled child and deterministic sparse archives."""
import json
import os
from pathlib import Path
from struct import pack_into
import subprocess
import sys
import tempfile
import unittest

from compatibility import image

binary = Path(sys.argv.pop(1)).resolve()

# Keep the inspector as the actual parent, even on hosts with ptrace_scope=1.
parent = """
import os, subprocess, sys
binary, path, output, program = sys.argv[1:]
child = subprocess.Popen([path, "-c", program, path], executable=sys.executable,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
assert child.stdout.readline() == b"ready\\n"
os.set_inheritable(child.stdin.fileno(), True)
os.execv(binary,[binary,"poe2","snapshot","--pid",str(child.pid),"--output",output])
"""
game = """
import ctypes, mmap, sys
from struct import pack_into
with open(sys.argv[1], "rb") as file:
    m = mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_COPY)
base = ctypes.addressof(ctypes.c_char.from_buffer(m))
pack_into("<Q",m,0x3048,base+0x1000)
pack_into("<QQ",m,0x1028,base+0x1400,base+0x1408)
pack_into("<Q",m,0x1400,base+0x1500)
pack_into("<Q",m,0x10b0,base+0x1500)
print("ready",flush=True)
sys.stdin.read()
"""


def fixture(root):
    data = bytearray(0x10000)
    base = 0x140000000

    def put(at, fmt, *values):
        pack_into("<"+fmt, data, at, *values)

    def ptr(at, *offsets):
        put(at, "Q"*len(offsets), *(base+n for n in offsets))

    def string(at, value):
        raw = value.encode("utf-16le")
        assert len(raw) <= 14
        data[at:at+len(raw)] = raw
        put(at+16, "QQ", len(raw)//2, 7)

    put(0x1000, "Q", base+0x2000)
    ptr(0x2028, 0x2200, 0x2208)
    ptr(0x2200, 0x2300)
    ptr(0x2090, 0x2300)
    ptr(0x2530, 0x3000)
    ptr(0x3098, 0x4000)
    put(0x3114, "I", 81)
    ptr(0x4008, 0x4100)
    put(0x4014, "B", 1)
    put(0x4100, "16s", "Village".encode("utf-16le"))
    ptr(0x35b8, 0x4200, 0x4208)
    ptr(0x4200, 0x4300)
    getters = {}
    for n, name in enumerate(["Stats", "Player", "Life", "NPC", "Monster", "ObjectMagicProperties",
                              "Positioned", "Render"]):
        method = 0x1800+8*n
        table = 0x5000+0x100*n
        getters[str(method)] = name
        ptr(table+16, method)
        ptr(0x6000+0x300*n, table)
    ptr(0x4310, 0x4400, 0x4418)
    ptr(0x4400, 0x6000, 0x6300, 0x6600)
    string(0x6320, "\u0407\U0001f640")
    put(0x6340, "B", 2)
    put(0x6344, "I", 525)
    put(0x67e0, "i", 56)
    ptr(0x35b0, 0x8000)
    ptr(0x8060, 0x8400)
    ptr(0x8420, 0x8500)
    put(0x8540, "i", 1024)
    ptr(0x8080, 0x8600, 0x8650, 0x8650)
    string(0x8608, "Test")
    string(0x8628, "\u0407\U0001f640")
    ptr(0x80a0, 0x8800, 0x8a10, 0x8a10)
    string(0x8800, "Test")
    string(0x8840, "\u0407\U0001f640")
    string(0x8860, "League")
    put(0x8a00, "BBB", 255, 2, 1)
    ptr(0x1108, 0x9000)
    ptr(0x9008, 0x9100)
    slots = {}
    for n, name in enumerate(["inventory", "stash", "passive_tree", "character_sheet", "market"]):
        slots[name] = dict(offset=8+8*n, vtable_rva=0x1600+8*n)
        ptr(0x9108+8*n, 0x9200+0x100*n)
        ptr(0x9200+0x100*n, 0x1600+8*n)
    put(0x9220, "I", 0x800)
    ptr(0x3710, 0xa000)
    put(0x3718, "Q", 2)
    ptr(0xa000, 0xa100, 0xa100, 0xa200)
    put(0xa019, "B", 1)
    ptr(0xa100, 0xa000, 0xa000, 0xa200)
    ptr(0xa200, 0xa000, 0xa100, 0xa000)
    for node, ident, entity in [(0xa100, 7, 0x4300), (0xa200, 8, 0xb000)]:
        put(node+32, "QQ", ident, base+entity)
        put(entity+0x98, "I", ident)
    ptr(0xb010, 0xb100, 0xb128)
    ptr(0xb100, 0x6c00, 0x6f00, 0x7200, 0x7500, 0xb500)
    ptr(0xb500, 0x5200)
    put(0xb6e0, "i", 712)
    put(0x7044, "I", 3)
    string(0x7660, "Unique")

    layout = dict(root_rva=0x1000, ingame_data_offset=0x230, image_size=len(data), image_sha256="a"*64,
                  component_getters=getters, player=dict(Ok=dict(name=32, level=64, experience=dict(Ok=68))),
                  gold=dict(Ok=dict(server_offset=0x5b0, data_offset=32, value_offset=64)),
                  panels=dict(Ok=dict(root_rva=0x1100, flags_offset=32, slots=slots)),
                  social=dict(Ok=dict(server_offset=0x5b0, party_offset=128, records_offset=160)),
                  entities=dict(Ok=dict(tree_offset=0x710, id_offset=0x98)))
    process = dict(pid=32, started=42, executable="PathOfExileSteam.exe", image_base=base)
    (root/"poe2.json").write_text(json.dumps(dict(schema=1, process=process, layout=layout)))
    (root/"maps.txt").write_text(f"{base:x}-{base+len(data):x} r--p 00000000 00:00 0\n")
    # Split inside a pointer and store the block index out of order.
    blocks = [dict(address=base+a, file_offset=a, length=b-a) for a,b in [(0x1004,len(data)),(0,0x1004)]]
    report = dict(schema=1, captured_at_unix_ms=1, source=dict(pid=32), bytes=len(data), truncated=False, blocks=blocks)
    (root/"memory.json").write_text(json.dumps(report))
    (root/"memory.bin").write_bytes(data)
    return data


class Snapshot(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def invoke(self, *args, code=0):
        p = subprocess.run(args, capture_output=True, timeout=5)
        self.assertEqual(p.returncode, code, p.stderr)
        return json.loads(p.stdout) if p.stdout else None

    def replay(self, code=0):
        return self.invoke(binary, "poe2", "replay", self.root, code=code)

    def test_record_and_replay(self):
        exe = self.root/"Path of Exile 2"/"PathOfExileSteam.exe"
        exe.parent.mkdir()
        exe.write_bytes(image().ljust(0x4000,b"\0"))
        out = self.root/"record"
        run = [sys.executable,"-c",parent,binary,exe,out,game]
        live = self.invoke(*run)
        self.assertEqual(live["snapshot"]["Ok"]["scene"],"login")
        self.assertEqual(out.stat().st_mode & 0o777,0o700)
        for p in out.iterdir():
            self.assertEqual(p.stat().st_mode & 0o777,0o600)
        self.assertLess((out/"memory.bin").stat().st_size,1024)
        self.assertIsNone(self.invoke(*run,code=1))
        saved = self.invoke(binary,"poe2","replay",out)
        self.assertEqual(saved["process"],live["process"])
        self.assertEqual(saved["snapshot"],live["snapshot"])
        self.assertEqual(saved["usage"]["read_bytes_reserved"],live["usage"]["read_bytes_reserved"])

    def test_complete(self):
        fixture(self.root)
        s = self.replay()["snapshot"]["Ok"]
        self.assertEqual(s["issues"],[])
        self.assertEqual(s["player"],{"name":"\u0407\U0001f640","level":2,"experience":525,"life":56,"class":None,"gold":1024})
        self.assertEqual(s["area"],dict(name="Village",in_town=True,change_key=81))
        self.assertEqual(s["social"]["local"]["league"],"League")
        self.assertIsNone(s["social"]["party"][0]["class_id"])
        self.assertEqual(s["entities"]["unique_monsters"][0]["life"],712)
        self.assertTrue(s["panels"]["inventory"])
        self.assertFalse(s["panels"]["stash"])

    def test_bad_fields_are_not_empty_state(self):
        data = fixture(self.root)
        for at, fmt, value in [(0x6344,"I",1760),(0x8a02,"B",2),(0xa110,"Q",0x14000a100),(0x9200,"Q",0)]:
            pack_into("<"+fmt,data,at,value)
        (self.root/"memory.bin").write_bytes(data)
        s = self.replay()["snapshot"]["Ok"]
        self.assertEqual({i["field"] for i in s["issues"]},{"experience","social","entities","panels"})
        self.assertNotIn("experience",s["player"])
        self.assertIsNone(s["entities"])
        self.assertIsNone(s["social"])
        self.assertIsNone(s["panels"]["inventory"])
        self.assertFalse(s["panels"]["stash"])

    def test_invalid_recording(self):
        for file, key, value in [("poe2","pid",33),("poe2","root_rva",2**32+4096),
                                 ("poe2","area",{}),("memory","file_offset",65536),("memory","address",0x140001002)]:
            fixture(self.root)
            path = self.root/(file+".json")
            obj = json.loads(path.read_text())
            owner = obj["blocks"][0] if file == "memory" else obj["process" if key=="pid" else "layout"]
            owner[key] = value
            path.write_text(json.dumps(obj))
            self.assertIsNone(self.replay(code=1))

    def test_unrecognized_state(self):
        data = fixture(self.root)
        pack_into("<Q",data,0x2200,0x140002500)
        (self.root/"memory.bin").write_bytes(data)
        self.assertIn("Err",self.replay(code=1)["snapshot"])
        self.assertIsNone(self.invoke(binary,"poe2","snapshot","--pid",str(os.getpid()),code=1))
        self.assertIsNone(self.invoke(binary,"poe2","snapshot","--pid","0",code=2))


if __name__ == "__main__":
    unittest.main()
