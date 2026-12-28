"""Game-independent Warframe display and relic evidence, including incomplete captures."""
import json
from pathlib import Path
from struct import pack_into
import subprocess
import sys
import tempfile
import unittest

binary = Path(sys.argv.pop(1)).resolve()
base = 0x140000000
heap = 0x200000000
filename = "/game/Warframe.x64.exe"
layout = dict(registry_vector_rva=0x1000,flash_instance_type_rva=0x1100,flash_instance_vtable_rva=0x1200,
              root_vtable_rva=0x1300,root_secondary_vtable_rva=0x1400,
              container_vtable_rva=0x1500,container_secondary_vtable_rva=0x1600,
              text_vtable_rva=0x1700,text_secondary_vtable_rva=0x1800,instance_name_offset=0xd0)


class Display(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.data = bytearray(0x10000)
        self.movies = set()
        self.blob = self.root/"scaleform-memory.bin"
        self.report = self.root/"ui.json"
        (self.root/"maps.txt").write_text(f"{base:x}-{base+8192:x} r--p 0 0:0 0 {filename}\n"
                                         f"{heap:x}-{heap+65536:x} rw-p 0 0:0 0 [heap]\n")
        self.header = dict(schema=5,captured_at_unix_ms=1,snapshot=dict(pid=47,movies=[]),
                           identity=dict(pid=47,executable=dict(path=filename,sha256="a"*64,size=8192)),
                           scaleform=layout.copy(),memory=dict(typed_reads=True,file=self.blob.name,
                           bytes=len(self.data)+16,truncated=False,blocks=[
                               dict(address=base+4096,length=16,file_offset=len(self.data)),
                               dict(address=heap,length=len(self.data),file_offset=0)]))

    def write(self):
        if 2 not in self.movies:
            pack_into("<QQ",self.data,32,heap+0x300,base+0x1100)
        raw = bytearray(16)
        pack_into("<QII",raw,0,heap,48,48)
        self.blob.write_bytes(self.data+raw)
        self.report.write_text(json.dumps(self.header))

    def movie(self,n,filename,labels):
        self.movies.add(n)
        segment = 0x1000+n*0x6000
        instance = heap+segment
        pack_into("<QQ",self.data,n*16,heap+0x300+n*16,base+0x1100)
        pack_into("<Q",self.data,0x300+n*16,instance)
        def put(offset,fmt,*values):
            pack_into("<"+fmt,self.data,segment+offset,*values)
        put(0,"QQ",base+0x1200,base+0x1100)
        put(0x88,"Q",instance+0x400)
        put(0xc8,"II",2560,1440)
        put(0xd8,"ffII",1,1,2560,1440)
        put(0x120,"Q",instance+0x200)
        put(0x200,"128s",b"/Lotus/Interface/"+filename+b".swf")
        put(0x400,"Q8xQ",base+0x1300,base+0x1400)
        put(0x4a0,"Q",instance)
        put(0x428,"QII",instance+0x500,8,8)
        put(0x500,"Q",instance+0x600)
        put(0x600,"Q8xQ",base+0x1500,base+0x1600)
        put(0x730,"QII",instance+0x800,len(labels)*8,len(labels)*8)
        for i,(name,text) in enumerate(labels):
            obj = 0x1000+i*0x400
            put(0x800+i*8,"Q",instance+obj)
            put(obj,"Q8xQ",base+0x1700,base+0x1800)
            put(obj+0xd0,"16s",name)
            put(obj+0x100,"II",len(text),len(text))
            put(obj+0x190,"Q",instance+obj+0x200)
            put(obj+0x200,"256s",text)

    def kiosk(self,duplicate=False,wrapped=False):
        fields = dict(matrix=128,parent=200,parent_control=192,name=208,alpha=248,flags=295,
                      leaf_definitions={"5888":304},definition_rects={"6400":16})
        self.binding = self.root/"display-bindings.json"
        self.binding.write_text(json.dumps(dict(schema=1,executable_sha256="a"*64,display=layout,
                                                geometry=fields,acquisition_consistent=True)))
        self.movie(0,b"ThemedSquadOverlay",[])
        self.movie(1,b"ItemInfoPopup",[])
        self.movie(2,b"InventoryTest",[])

        def node(slot,name,parent,children=(),text=None,rect=(0,100,0,20)):
            pack_into("<Q8xQ",self.data,slot,base+(0x1500 if children else 0x1700),
                      base+(0x1600 if children else 0x1800))
            pack_into("<16f",self.data,slot+128,1,0,0,0,0,1,0,0,0,0,1,0,200,400,0,1)
            pack_into("<QQ16s",self.data,slot+192,heap+slot+0x350,heap+parent if parent else 0,name)
            pack_into("<ff",self.data,slot+248,1,0)
            self.data[slot+295] = self.data[slot+0x358] = 1
            if children:
                pack_into("<QII",self.data,slot+304,heap+slot+0x200,len(children)*8,len(children)*8)
                for i,child in enumerate(children):
                    pack_into("<Q",self.data,slot+0x200+8*i,heap+child)
            else:
                pack_into("<Q",self.data,slot+304,heap+slot+0x300)
                pack_into("<Q8x4f",self.data,slot+0x300,base+0x1900,*(v*20 for v in rect))
                if text:
                    pack_into("<Q",self.data,slot+0x190,heap+slot+0x200)
                    pack_into("<256s",self.data,slot+0x200,text.encode())

        node(0x1600,b"TitleBar",0,[0x2000])
        node(0x2000,b"Title",0x1600,[0x2400])
        node(0x2400,b"Label",0x2000,text="<b>INVENTORY/DUCAT KIOSK</b>")
        node(0x7600,b"Popup",0,[0x8000,0x8400,0x8800])
        node(0x8000,b"Title",0x7600,text="Braton&nbsp;Prime &amp; Parts")
        if wrapped:
            node(0x8400,b"TitleBg",0x7600,[0x9400])
            node(0x9400,b"",0x8400,rect=(0,480,0,360))
        else:
            node(0x8400,b"TitleBg",0x7600,rect=(0,480,0,360))
        node(0x8800,b"TagContainer",0x7600,[0x8c00,0x9000] if duplicate else [0x8c00])
        node(0x8c00,b"Label",0x8800,text="\ue162 45")
        if duplicate:
            node(0x9000,b"Label",0x8800,text="\uf8ff 15")

    def test_kiosk(self):
        self.kiosk()
        out = self.root/"display"
        result = self.invoke("ducats","--save",out)["state"]["value"]
        self.assertTrue(result["kiosk_open"])
        self.assertEqual(result["hover"],dict(title="Braton Prime & Parts",ducats=45,scale=1,
                                              viewport=[2560,1440],panel=[20,40,500,400],
                                              price_label=[30,60,130,80]))
        replay = json.loads(subprocess.check_output([binary,"warframe","ui","ducats","--capture",out]))
        self.assertEqual(replay["state"]["value"]["hover"],result["hover"])
        self.assertEqual((out/"display-bindings.json").stat().st_mode & 0o777,0o600)
        self.invoke("ducats","--save",out,code=1)
        self.data[0x7600+295] = 0
        self.assertIsNone(self.invoke("ducats")["state"]["value"]["hover"])
        self.kiosk(duplicate=True)
        self.assertEqual(self.invoke("ducats")["state"]["status"],"unavailable")

    def test_tree_consistency_and_contract(self):
        self.kiosk()
        def tree(*args):
            return self.invoke("tree","ItemInfo",*args)["movies"][0]
        self.assertEqual(tree("--limit","2")["status"],"unavailable")
        self.assertEqual(len(tree()["value"]["nodes"]),5)
        self.invoke("tree","missing",code=1)
        self.invoke("tree","ItemInfo","--limit","0",code=2)
        self.data[0x8c00+0x358] = 0
        self.assertEqual(tree()["value"]["nodes"][-1]["unavailable"],"expired display parent")
        self.assertEqual(self.invoke("ducats")["state"]["status"],"unavailable")
        self.kiosk()
        meta = json.loads(self.binding.read_text())
        meta["acquisition_consistent"] = False
        self.binding.write_text(json.dumps(meta))
        self.assertFalse(tree()["value"]["consistent"])
        self.assertEqual(self.invoke("ducats")["state"]["status"],"unavailable")
        meta["executable_sha256"] = "b"*64
        self.binding.write_text(json.dumps(meta))
        self.invoke("ducats",code=1)
        meta["executable_sha256"] = "a"*64
        meta["geometry"]["matrix"] = 2**32
        self.binding.write_text(json.dumps(meta))
        self.invoke("tree","ItemInfo",code=1)

    def test_named_background_can_delegate_its_bounds(self):
        self.kiosk(wrapped=True)
        hover = self.invoke("ducats")["state"]["value"]["hover"]
        # The extra parent contributes one more (10, 20) translation.
        self.assertEqual(hover["panel"], [30,60,510,420])
        self.assertEqual(hover["ducats"], 45)

    def inline(self, obj, value):
        self.assertLessEqual(len(value), 15)
        pack_into("<15sB", self.data, obj+0x1a8, value, 15-len(value))

    def test_kiosk_uses_recorded_label_storage(self):
        self.kiosk()
        meta = json.loads(self.binding.read_text())
        meta["display"].update(children_offset=0x130, label_string_offset=0x1a8)
        self.binding.write_text(json.dumps(meta))
        for slot in (0x2400, 0x8000):
            pack_into("<Q7xB", self.data, slot+0x1a8, heap+slot+0x200, 255)
        self.inline(0x8400, b"")
        self.inline(0x8c00, "\ue162 65".encode())
        result = self.invoke("ducats", "--save", self.root/"typed")["state"]["value"]
        self.assertEqual(result["hover"]["ducats"], 65)
        saved = json.loads((self.root/"typed"/"display-bindings.json").read_text())
        self.assertEqual(saved["display"]["label_string_offset"], 0x1a8)
        self.data[0x8c00+0x1a8+15] = 42
        self.assertEqual(self.invoke("ducats")["state"]["status"], "unavailable")

    def selection(self,*eras):
        self.movie(0,b"ThemedProjectionManager",[(b"Header",b"EQUIP FOR MISSION")]+[(b"Era",e) for e in eras])

    def invoke(self,command,*args,code=0):
        self.write()
        source = [self.root] if command=="replay" else ["--capture",self.root]
        p = subprocess.run([binary,"warframe","ui",command,*source,*args],capture_output=True,timeout=5)
        self.assertEqual(p.returncode,code,p.stderr)
        if not code:
            return json.loads(p.stdout)

    def test_typed_and_discovered(self):
        self.selection(b"MESO ERA")
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b" Part "), (b"Title",b"Not a part"),
                                                 (b"ItemName",b"Other Part")])
        live = self.invoke("state")["state"]["value"]
        self.assertEqual(live["metrics"]["flash_candidates"],3)
        self.assertEqual(len(live["snapshot"]["movies"]),2)
        self.assertEqual(self.invoke("movies")["snapshot"],live["snapshot"])
        actual = self.invoke("relic")
        self.assertEqual(actual["selection"]["value"]["era"],"meso")
        self.assertEqual(actual["rewards"]["value"]["names"],["Part","Other Part"])
        replay = self.invoke("replay")
        self.assertEqual(replay["recorded_snapshot"]["movies"],[])
        self.assertEqual(replay["snapshot"],live["snapshot"])
        self.assertEqual(replay["rewards"]["value"]["names"],["Part","Other Part"])
        found = self.invoke("objects","Reward","--limit","1","--text-bytes","3")
        fields = found["movies"][0]["objects"]["value"]
        self.assertTrue(fields["truncated"])
        self.assertFalse(fields["objects"][0]["terminated"])
        self.assertEqual(fields["objects"][0]["text"]," Pa")
        self.invoke("objects","missing",code=1)

    def test_semantic_labels_preserve_raw_diagnostics(self):
        self.movie(0,b"ThemedProjectionManager",[(b"Header",b"<b>Equip&nbsp;for Mission</b>"),
                                                (b"Era",b"  Meso\xc2\xa0 Era (2) "), (b"Hint",b"AXI ERASER")])
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b"<i>Paris&nbsp; Prime</i>")])
        result = self.invoke("relic")
        self.assertEqual(result["selection"]["value"]["era"],"meso")
        self.assertEqual(result["rewards"]["value"]["names"],["Paris Prime"])
        raw = self.invoke("objects","Reward")["movies"][0]["objects"]["value"]["objects"]
        self.assertEqual(raw[0]["text"],"<i>Paris&nbsp; Prime</i>")
        self.selection(b"LITH ERASER")
        self.assertEqual(self.invoke("relic")["selection"]["status"],"unavailable")
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b"<b>Loading...</b>")])
        self.assertEqual(self.invoke("relic")["rewards"]["status"],"unavailable")

    def test_derived_storage_short_and_external_labels(self):
        self.selection(b"AXI ERA")
        self.movie(1, b"ProjectionRewardChoice", [(b"ItemName", b"Old"), (b"ItemName", b"Other")])
        self.header["scaleform"].update(children_offset=0x148, label_string_offset=0x1a8)
        for segment in (0x1000, 0x7000):
            pack_into("<QII", self.data, segment+0x748, heap+segment+0x800, 16, 16)
            pack_into("<16x", self.data, segment+0x730)
        pack_into("<Q7xB", self.data, 0x21a8, heap+0x2200, 255)
        self.inline(0x2400, b"MESO ERA")
        self.inline(0x8000, b"Fang Prime")
        self.inline(0x8400, b"Paris Prime Set")
        actual = self.invoke("relic")
        self.assertEqual(actual["selection"]["value"]["era"], "meso")
        self.assertEqual(actual["rewards"]["value"]["names"], ["Fang Prime", "Paris Prime Set"])
        row = self.invoke("objects", "Reward", "--text-bytes", "3")["movies"][0]["objects"]["value"]["objects"][0]
        self.assertEqual(row["text"], "Fan")
        self.assertFalse(row["terminated"])
        self.data[0x85a8+15] = 30
        self.assertEqual(self.invoke("relic")["rewards"]["status"], "unavailable")
        del self.header["scaleform"]["children_offset"]
        self.assertEqual(self.invoke("state")["adapter"]["status"], "unsupported")

    def test_ambiguous_or_not_ready(self):
        self.selection(b"LITH ERA",b"AXI ERA")
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b"Loading...")])
        result = self.invoke("relic")
        self.assertEqual(result["selection"]["status"],"unavailable")
        self.assertEqual(result["rewards"]["status"],"unavailable")
        self.selection(b"LITH ERA",b"MESO ERA",b"NEO ERA",b"AXI ERA")
        self.assertEqual(self.invoke("relic")["selection"]["value"]["era"],"all")
        self.selection(b"REQUIEM")
        self.assertEqual(self.invoke("relic")["selection"]["value"]["era"],"requiem")
        pack_into("<Q",self.data,0x14a0,heap)
        self.assertEqual(self.invoke("relic")["selection"]["status"],"unavailable")

    def test_capture_roundtrip(self):
        self.selection(b"MESO ERA")
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b"Braton Prime")])
        for terms in [[],["Braton Prime"]]:
            out = self.root/("graph" if terms else "typed")
            info = self.invoke("capture",out,*terms)["evidence"]
            self.assertEqual(info["movies"],2)
            self.assertEqual(out.stat().st_mode & 0o777,0o700)
            self.assertEqual((out/"ui.json").stat().st_mode & 0o777,0o600)
            doc = json.loads((out/"ui.json").read_text())
            self.assertEqual(doc["memory"]["typed_reads"],not terms)
            self.assertEqual(doc["memory"]["bytes"],len((out/"scaleform-memory.bin").read_bytes()))
            if terms:
                self.assertEqual(doc["text"]["terms"][0]["matches"][0]["encoding"],"utf8")
            result = json.loads(subprocess.check_output([binary,"warframe","ui","replay",out],timeout=5))
            self.assertEqual(result["recorded_snapshot"],result["snapshot"])
            if not terms:
                self.assertEqual(result["selection"]["value"]["era"],"meso")
                self.assertEqual(result["rewards"]["value"]["names"],["Braton Prime"])
            self.invoke("capture",out,code=1)

    def test_text_match(self):
        self.selection(b"LITH ERA")
        self.data[0xa000:0xa010] = "LITH ERA".encode("utf-16le")
        found = self.invoke("find","LITH ERA","LITH ERA")["text"]["terms"]
        self.assertEqual(len(found),1)
        by_encoding = {m["encoding"]:m for m in found[0]["matches"]}
        self.assertEqual(by_encoding["utf16le"]["address"],heap+0xa000)
        self.assertEqual(by_encoding["utf8"]["references"][0]["pointer_address"],heap+0x2590)
        self.invoke("find",code=2)

    def test_no_silent_fallback_to_discovery(self):
        self.selection(b"NEO ERA")
        self.header["scaleform"]["flash_instance_type_rva"] += 8
        self.assertEqual(self.invoke("state")["state"]["status"],"unavailable")
        self.assertEqual(len(self.invoke("movies")["snapshot"]["movies"]),1)
        self.header["memory"]["typed_reads"] = False
        self.assertEqual(self.invoke("relic")["selection"]["value"]["era"],"neo")
        self.header["scaleform"]["root_vtable_rva"] += 1
        self.assertEqual(self.invoke("state")["adapter"]["status"],"unsupported")

    def test_different_instance_field(self):
        self.selection(b"LITH ERA")
        self.movie(1,b"ProjectionRewardChoice",[(b"ItemName",b"Test Prime")])
        self.header["scaleform"]["instance_name_offset"] = 0xc8
        observed = self.invoke("relic")
        self.assertEqual(observed["selection"]["status"],"available")
        self.assertEqual(observed["rewards"]["status"],"unavailable")
        self.header["scaleform"]["instance_name_offset"] = None
        self.assertEqual(self.invoke("objects","Reward")["movies"][0]["objects"]["status"],"unavailable")


if __name__=="__main__":
    unittest.main()
