"""Warframe observation formats and explicit coverage without any live game."""
import json
from pathlib import Path
from struct import pack, pack_into
import subprocess
import sys
import tempfile
import unittest

binary = Path(sys.argv.pop(1)).resolve()

parent = """
import os, subprocess, sys
binary, output = sys.argv[1:]
program = '''
import ctypes, sys
value = ctypes.create_string_buffer(b"retinue")
print(ctypes.addressof(value),flush=True)
sys.stdin.read()
'''
child = subprocess.Popen([sys.executable,"-c",program],stdin=subprocess.PIPE,stdout=subprocess.PIPE)
address = child.stdout.readline().strip().decode()
os.set_inheritable(child.stdin.fileno(),True)
os.execv(binary,[binary,"memory","capture","--pid",str(child.pid),"--scope","readable",
                 "--range",address+":7",output])
"""


class Memory(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.source = self.home/"source"
        self.source.mkdir()
        data = bytearray(256)
        pack_into("<Q",data,0,0x1040)
        pack_into("<Q",data,64,0x10a0)
        data[17:26] = b"some text"
        data[128:137] = b"some text"
        self.record(data,[(0,20),(20,80),(128,256)])

    def record(self,data,ranges,ui=False):
        (self.source/"maps.txt").write_text("1000-900000 rw-p 0 0:0 0 [heap]\n")
        blocks = []
        stored = bytearray()
        for a,b in ranges:
            blocks.append(dict(address=0x1000+a,length=b-a,file_offset=len(stored)))
            stored.extend(data[a:b])
        filename = "scaleform-memory.bin" if ui else "memory.bin"
        (self.source/filename).write_bytes(stored)
        memory = dict(blocks=blocks,bytes=len(stored),truncated=False)
        if ui:
            document = dict(schema=4,captured_at_unix_ms=42,snapshot=dict(pid=17),memory=dict(memory,file=filename))
            (self.source/"memory.json").unlink(missing_ok=True)
            (self.source/"ui.json").write_text(json.dumps(document))
        else:
            document = dict(schema=1,captured_at_unix_ms=42,source=dict(kind="live",pid=17),**memory)
            (self.source/"memory.json").write_text(json.dumps(document))

    def invoke(self,command,*args,source=None,code=0,raw=False):
        flags = ["--capture",source or self.source] if command != "replay" else []
        result = subprocess.run([binary,"warframe","memory",command,*flags,*args],
                                capture_output=True,timeout=4)
        self.assertEqual(result.returncode,code,(command,result.stderr))
        if code:
            self.assertFalse(result.stdout)
        elif raw:
            return result.stdout
        else:
            return json.loads(result.stdout)

    def test_coverage(self):
        mappings = self.invoke("maps")
        self.assertEqual([(r["start"],r["end"]) for r in mappings["searchable_ranges"]],
                         [(4096,4176),(4224,4352)])
        self.assertEqual(self.invoke("read","0x1011","9",raw=True),b"some text")
        self.invoke("read","0x1040","128",code=1)
        found = self.invoke("find","some text","--range","4096:144","--range","0x1080:10")
        self.assertEqual([m["address"] for m in found["matches"]],[4113,4224])
        self.assertEqual(found["candidate_bytes"],96)
        limited = self.invoke("scan","0x73:6f_6D 65","--limit","1")
        self.assertTrue(limited["coverage"]["match_limited"])
        self.assertEqual(limited["searched_bytes"],21)
        budget = self.invoke("find","some text","--max-bytes","20")
        self.assertEqual(budget["matches"],[])
        self.assertTrue(budget["coverage"]["work_limited"])
        self.assertEqual(self.invoke("find","--scope","image","some")["candidate_bytes"],0)

    def test_explicit_child_process_and_replay(self):
        out = self.home/"sample"
        result = subprocess.run([sys.executable,"-c",parent,binary,out],capture_output=True,timeout=5)
        self.assertEqual(result.returncode,0,result.stderr)
        capture = json.loads(result.stdout)
        self.assertEqual(capture["bytes"],7)
        self.assertEqual(capture["source"]["pid"],capture["source"]["identity"]["pid"])
        address = str(capture["blocks"][0]["address"])
        data = subprocess.check_output([binary,"memory","read",address,"7","--capture",out],timeout=5)
        self.assertEqual(data,b"retinue")
        missing = subprocess.run([binary,"memory","maps"],capture_output=True,timeout=5)
        self.assertEqual(missing.returncode,2)

    def test_contiguous_backing_across_two_mappings(self):
        path = self.source/"maps.txt"
        path.write_text("1000-1014 rw-p 0 0:0 0 [heap]\n1014-2000 rw-p 0 0:0 0 [heap]\n")
        self.assertEqual(self.invoke("read","0x1011","9",raw=True),b"some text")
        self.assertEqual(len(self.invoke("find","some text")["matches"]),2)
        out = self.home/"merged"
        self.invoke("capture",out,"--range","0x1011:9")
        self.assertEqual(self.invoke("read","0x1011","9",source=out,raw=True),b"some text")
        path.write_text("1000-1014 rw-p 0 0:0 0 [heap]\n1014-2000 r--p 0 0:0 0 [heap]\n")
        self.invoke("read","0x1011","9",code=1)
        self.assertFalse(self.invoke("find","some text")["matches"])

    def test_chunk_boundary_and_gap(self):
        chunk = 4<<20
        data = bytearray(chunk+64)
        data[chunk-3:chunk+3] = b"abcdef"
        self.record(data,[(0,len(data))])
        self.assertEqual([v["address"] for v in self.invoke("find","abcdef")["matches"]],[4096+chunk-3])
        self.record(data,[(0,chunk),(chunk+1,len(data))])
        self.assertFalse(self.invoke("find","abcef")["matches"])

    def test_paths(self):
        hits = self.invoke("refs","0x1090","--length","32")
        self.assertEqual(hits["matches"],[dict(address=4160,region="[heap]",pointer=4256)])
        path = self.invoke("path","4096","0x10a0","--block-size","16")
        self.assertEqual([p["pointer_address"] for p in path["path"]["hops"]],[4096,4160])
        limited = self.invoke("path","4096","0x10a0","--block-size","16","--depth","0")
        self.assertTrue(limited["path"]["coverage"]["depth_limited"])
        self.assertEqual(limited["path"]["hops"],[])
        self.invoke("path","0x1060","4096",code=1)

    def test_selected_recording(self):
        out = self.home/"subset"
        saved = self.invoke("capture",out,"--range","0x1011:5","--range","0x1013:7")
        self.assertEqual(saved["bytes"],9)
        self.assertEqual((out/"memory.bin").read_bytes(),b"some text")
        self.assertEqual((out/"memory.bin").stat().st_mode & 0o777,0o600)
        self.assertEqual(saved,json.loads((out/"memory.json").read_text()))
        self.assertEqual(self.invoke("read","0x1011","9",raw=True,source=out),b"some text")
        self.invoke("read","0x1010","1",source=out,code=1)
        self.invoke("capture",out,"--range","0x1000:8",code=1)
        partial = self.invoke("capture",self.home/"partial","--range","0x1040:80")
        self.assertTrue(partial["truncated"])
        walk = self.invoke("capture",self.home/"roots","--root","4096","--block-size","16")
        self.assertEqual(walk["walks"][0]["blocks"],3)
        self.assertEqual(walk["bytes"],48)

    def test_ui_evidence(self):
        self.record(b"test",[(0,4)],ui=True)
        self.assertEqual(self.invoke("read","4096","4",raw=True),b"test")
        report = self.source/"ui.json"
        self.assertEqual(self.invoke("maps",source=report)["source"]["capture"]["schema"],4)
        doc = json.loads(report.read_text())
        doc["memory"]["file"] = "../other"
        report.write_text(json.dumps(doc))
        self.invoke("maps",code=1)

    def test_journal(self):
        file = self.home/"timeline"
        args = (file,"--range","4096:8","--range","0x1060:8","--seconds","0.04","--interval-ms","10")
        summary = self.invoke("watch",*args)
        self.assertEqual(summary["stop"],"duration")
        self.assertEqual(summary["samples"],summary["unavailable_reads"])
        self.assertEqual(file.stat().st_mode & 0o777,0o600)
        self.invoke("watch",*args,code=1)
        last = summary["retained_through_sample"]
        replay = self.invoke("replay",file,"--sample",str(last))
        self.assertEqual(replay["summary"],summary)
        self.assertTrue(replay["complete"])
        self.assertEqual(replay["stored_samples"],1)
        blocks = replay["sample"]["data"]["blocks"]
        self.assertEqual(blocks[0]["hex"],pack("<Q",4160).hex())
        self.assertIn("error",blocks[1])
        self.invoke("replay",file,"--sample",str(last+1),code=1)
        lines = file.read_bytes().splitlines(keepends=True)
        file.write_bytes(b"".join(lines[:2])+b'{"kind":"summ')
        self.assertFalse(self.invoke("replay",file,"--sample","0")["complete"])
        self.invoke("replay",file,"--sample","1",code=1)
        file.write_bytes(b"".join(lines)+lines[1])
        self.invoke("replay",file,code=1)

    def test_reject_invalid_bounds(self):
        self.invoke("scan","invalid",code=2)
        self.invoke("path","1","2","--stride","3",code=2)
        self.invoke("find","x","--range","0xffffffffffffffff:2",code=2)
        self.invoke("read","4096","1048577",code=2)
        self.invoke("maps","--pid","1",code=2)
        self.invoke("watch",self.home/"out","--range","4096:8","--range","4100:8",code=2)
        self.assertFalse((self.home/"out").exists())


if __name__ == "__main__":
    unittest.main()
