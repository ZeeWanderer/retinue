"""Combat binding, measurement and offline replay with no running game."""
import copy
import hashlib
import json
from pathlib import Path
from struct import pack, pack_into
import subprocess
import sys
import tempfile
import unittest

binary = Path(sys.argv.pop(1)).resolve()
heap = 0x2000000
owner = heap + 0x1000
base = 0x180000000


def consumer(case):
    """One bounded function. The exit is a real instruction, not padding."""
    code = bytearray.fromhex("48 8b 9e a8 03 00 00 90 8b be b0 03 00 00")
    if case == "different-owner":
        code[9] = 0xbf
    if case == "cursor-write":
        code.extend(bytes.fromhex("31 db"))
    code.extend(bytes.fromhex("48 8b 0b 4c 8b 31" if case == "scratch" else "48 8b 03 4c 8b 30"))
    if case == "wrong-chain":
        code[-1] = 0x31

    def branch(zero, target):
        if case == "short":
            code.extend(pack("<Bb", 0x74 if zero else 0x75, target - len(code) - 2))
        else:
            code.extend(pack("<BBi", 0x0f, 0x84 if zero else 0x85, target - len(code) - 6))

    exit_at = {"middle": 0x71, "outside": 0x210, "early": 0x34}.get(case, 0x70)
    if case != "legacy":
        code.extend(bytes.fromhex({"narrow": "45 85 f6", "different-test": "4d 85 ee"}.get(case, "4d 85 f6")))
        branch(case != "reversed", 0x74 if case == "divergent" else exit_at)
    code.extend(bytes.fromhex("41 80 be 6e 01 00 00 00"))
    branch(False, exit_at)
    code.extend(bytes.fromhex("45 0f 2f 56 1c"))
    if case == "unreachable":
        code.extend(bytes.fromhex("eb 13"))
    code.extend(bytes.fromhex("41 80 7e 3f ff 4d 8d 46 30 48 8b 46 30 48 8b 08 48 8b 01"))
    if case == "record-write":
        code.extend(bytes.fromhex("45 31 f6"))
    code.extend(bytes.fromhex("41 8b 47 40" if case == "other-color" else "41 8b 46 40"))
    code.extend(bytes.fromhex("41 8b 56 4c 49 8d 4e 60"))
    if case == "renamed":
        # r14 -> r15, including the operands in the null guard.
        for old, new in [("4c 8b 30", "4c 8b 38"), ("4d 85 f6", "4d 85 ff"),
                         ("80 be", "80 bf"), ("2f 56", "2f 57"), ("80 7e", "80 7f"),
                         ("8d 46", "8d 47"), ("41 8b 46", "41 8b 47"), ("8b 56", "8b 57"), ("8d 4e", "8d 4f")]:
            code = code.replace(bytes.fromhex(old), bytes.fromhex(new))
    return code.ljust(0x70, b"\x90") + bytes.fromhex("48 83 c3 08 c3")


def image(shift, fault):
    """Synthetic PE, including a chained function enclosing the display initializer."""
    raw = bytearray(0xc000)
    raw[:2] = b"MZ"
    pack_into("<I", raw, 0x3c, 0x80)
    pack_into("<4sHH12xH", raw, 0x80, b"PE\0\0", 0x8664, 3, 240)
    pack_into("<H2xI12xIQ24xII", raw, 0x98, 0x20b, 0x7000, 0x1000, base, len(raw), 0x1000)
    for i, (at, size, flags) in enumerate([(0x1000, 0x7000, 0x60000020),
                                            (0x8000, 0x2000, 0x40000040),
                                            (0xa000, 0x2000, 0xc0000040)]):
        pack_into("<IIII12xI", raw, 0x190+40*i, size, at, size, at, flags)
    rows = [0x2000, 0x2500, 0x3000, 0x4000, 0x4080, 0x5000, 0x5200, 0x5600, 0x5a00]
    pack_into("<I", raw, 0x104, 16)
    pack_into("<II", raw, 0x120, 0x9000, len(rows)*12)
    for i, start in enumerate(rows):
        unwind = 0x9400+i*32
        end = 0x4080 if start == 0x4000 else start+(0x400 if start in (0x3000, 0x4080) else 0x200)
        pack_into("<III", raw, 0x9000+i*12, start+shift, end+shift, unwind)
        raw[unwind] = 1
        if start == 0x4080:
            raw[unwind] = 0x21
            pack_into("<III", raw, unwind+4, 0x4000+shift, 0x4080+shift, unwind-32)

    def emit(at, *chunks):
        at += shift
        for chunk in chunks:
            if isinstance(chunk, str):
                chunk = bytes.fromhex(chunk)
            if isinstance(chunk, int):
                chunk = pack("<i", chunk-at-4)
            raw[at:at+len(chunk)] = chunk
            at += len(chunk)

    for i, (name, ctor) in enumerate([(b"LotusHudRedux", 0x2000), (b"LotusHudStatus", 0x3000),
                                      (b"FlashInstanceImpl", 0x2500)]):
        text = 0x8000+128*i
        pack_into("<64s64s", raw, text, name, b"/EE/Types/UISys/" if i == 2 else b"/Lotus/Types/Game/")
        thunk = 0x1b00+32*i
        emit(thunk, "e9", ctor+shift)
        emit(0x1000+256*i, "48 8d 15", text, "48 8d 4c 24 50 e8 00 00 00 00 48 8d 15", text+64,
             "48 8d 4c 24 58 8b 18 e8 00 00 00 00 c7 44 24 38 10 00 00 00 48 8d 0d", thunk+shift,
             "c7 44 24 30 00 00 00 00 4c 8d 0d 00 00 00 00 48 89 4c 24 28 44 8b c3 8b 10 48 8d 0d",
             0xb000+64*i, "c6 44 24 20 00 e8", 0x7000)
        pack_into("<4Q", raw, 0x8600+64*i, *([base+0x7000]*4))
    emit(0x2000, "48 8b d9 e8 00 00 00 00 33 ff 48 8d 35 00 00 00 00 48 8d 05", 0x8600,
         "48 89 03 48 89 73 28 ff 05 00 00 00 00 48 89 73 30")
    emit(0x2500, "e8 00 00 00 00 48 8d 05", 0x8680, "33 ff 48 89 03")
    emit(0x3000, "4c 8b f1 e8 00 00 00 00 45 33 ed 49 8d 9e e8 02 00 00 48 8d 05", 0x8640,
         "b9 10 00 00 00 49 89 06 66 45 89 ae d8 02 00 00 4d 89 ae 30 0c 00 00 4d 89 ae 38 0c 00 00",
         "49 8d 8e 30 0c 00 00 ba 37 00 00 00 e8 00 00 00 00 49 8b 9e 30 0c 00 00 41 8b be 38 0c 00 00 48 03 fb 48 3b df")
    emit(0x3100, "ba 01 00 00 00 b9 90 01 00 00 e8 00 00 00 00 48 8b f0 48 8d 48 60 "
         "44 88 28 4c 89 68 04 4c 89 68 0c 4c 89 68 14 4c 89 68 1c 4c 89 68 24 "
         "44 88 68 30 c6 40 3f 0f 44 89 68 40 c7 40 44 00 00 80 3f "
         "66 c7 40 48 01 00 44 88 68 4a 44 89 68 4c 44 88 68 50 e8 00 00 00 00 "
         "4c 89 a6 60 01 00 00 ff 05 00 00 00 00 c7 86 68 01 00 00 ff ff ff ff "
         "66 44 89 ae 6c 01 00 00 c6 86 6e 01 00 00 01 44 88 ae 70 01 00 00 "
         "66 c7 86 7f 01 00 00 0f 00 c6 86 8f 01 00 00 0f e8 00 00 00 00 "
         "48 89 30 c7 40 0c 01 00 00 00 c7 40 08 01 00 00 00 48 8b 0b 48 89 03 "
         "90 48 83 c3 08 48 3b df 0f 85", 0x3100+shift)
    if fault == "stride":
        raw[0x3106+shift] = 0x80
    pack_into("<32s16s", raw, 0x8300, b"TargetHit", b".Label")
    emit(0x4000, "48 8b 05", 0xa000, "48 8d 55 bf 48 8b 49 28 48 ff c8 49 89 7b 18 "
         "48 a9 fd ff ff ff 4d 89 63 20 4d 89 6b e8 41 0f 94 c5 "
         "48 8b 09 4d 89 73 e0 4d 89 7b d8 49 89 73 10 e8", 0x5000+shift)
    emit(0x4090, "48 8d 15", 0x8300, "49 8b 06 48 89 83 a8 03 00 00 41 8b 46 08 89 83 b0 03 00 00 "
         "41 8b 46 0c 89 83 b4 03 00 00 48 8b 8b a8 03 00 00 4c 8d 05", 0x8320,
         "44 8b f8 48 8b 14 f9 48 8b 0a 48 8d 55 bf 89 81 68 01 00 00 48 8d 4d ff e8 00 00 00 00 "
         "48 8b 8b a8 03 00 00 48 8b f0 48 b8 00 00 00 10 00 00 00 ff 48 8b 14 f9 4c 8b 32 "
         "49 39 86 78 01 00 00 72 01 49 8b 8e 70 01 00 00 e8 00 00 00 00 48 b8 00 00 00 10 00 00 00 ff "
         "0f 10 06 41 0f 11 86 70 01 00 00")
    if fault == "ambiguous":
        emit(0x4100, "48 8d 15", 0x8300)
    emit(0x5000, "4c 8b 81 30 0c 00 00 4c 8d 4c 24 40 8b 89 38 0c 00 00")
    emit(0x5200, "48 8b 05", 0xa008 if fault == "mode" else 0xa000, "4c 8b fa 48 ff c8 4c 8b e9 48 a9 fd ff ff ff "
         "41 0f b7 85 d8 02 00 00 66 89 86 6c 01 00 00 b8 d3 4d 62 10 41 0f b7 8d d8 02 00 00 "
         "ff c1 f7 e1 c1 ea 06 69 c2 e8 03 00 00 2b c8 66 41 89 8d d8 02 00 00")
    emit(0x5600, bytes([0x90])*0x200)
    emit(0x5600, consumer(fault or "legacy"))
    if fault == "second-site":
        emit(0x5700, consumer("short"))
    if fault in ("second-owner", "decoy"):
        emit(0x5000, bytes([0x90])*0x200)
        emit(0x5000, "4c 8b 81 30 0c 00 00 4c 8d 4c 24 40 8b 89 38 0c 00 00")
        emit(0x5100, consumer("wrong-chain" if fault == "decoy" else "legacy"))
    emit(0x5a00, "80 7d 63 00 74 01 48 8b 85 60 01 00 00 48 8b 10 48 85 d2 "
         "49 8b 9e 30 0c 00 00 41 8b be 38 0c 00 00 48 8b 05", 0xa000,
         "48 89 b4 24 50 01 00 00 40 32 f6 48 ff c8 4c 89 bc 24 40 01 00 00 0f 29 b4 24 30 01 00 00 48 a9 fd ff ff ff")
    return raw


def capture(root, shift=0, fault="", executable=None):
    if executable is None:
        executable = root/"Warframe.x64.exe"
        executable.write_bytes(image(shift, fault))
    raw = executable.read_bytes()
    data = bytearray(0x10000)
    pack_into("<Q32xQQ", data, 0x1000, base+0x8600, heap+0x2000, heap+0x2008)
    pack_into("<QQ", data, 0x2000, heap+0x3000, heap+0x2100)
    pack_into("<Q", data, 0x2100, base+0x8680)
    pack_into("<Q", data, 0x3000, base+0x8640)
    pack_into("<H", data, 0x32d8, 999)
    for vector, entries in [(0x13a8, 0x4000), (0x3c30, 0x4200)]:
        pack_into("<QII", data, vector, heap+entries, 440, 440)
        for i in range(55):
            pack_into("<Q", data, entries+8*i, heap+0x4400+8*i)
    for i in range(55):
        start = 0x5000+i*400
        pack_into("<Q", data, 0x4400+8*i, heap+start)
        text = f"TargetHit{i+1}.Label".encode()
        pos = 0xb000+i*32
        data[pos:pos+len(text)] = text
        pack_into("<QI3xB", data, start+0x170, heap+pos, len(text), 255)
    pack_into("<16s", data, 0x5030, b"127<Fire>")
    if fault == "labels":
        data[0xb000] = 0
    if fault == "owners":
        data[0x4200] ^= 1
    if fault == "duplicate":
        data[0x1800:0x1bb8] = data[0x1000:0x13b8]
    identity = dict(pid=42, executable=dict(path=str(executable), size=len(raw), sha256=hashlib.sha256(raw).hexdigest()))
    (root/"maps.txt").write_text(f"{heap:x}-{heap+len(data):x} rw-p 0 00:00 0\n"
                                 f"{base:x}-{base+len(raw):x} r--p 0 00:00 0 {executable}\n")
    (root/"memory.bin").write_bytes(data+pack("<Q", 3))
    blocks = [dict(address=heap, length=len(data), file_offset=0),
              dict(address=base+0xa000, length=8, file_offset=len(data))]
    manifest = dict(schema=1, captured_at_unix_ms=123, duration_ms=0, roots=[owner],
                    source=dict(pid=42, kind="live", identity=identity),
                    bytes=len(data)+8, truncated=False, blocks=blocks)
    (root/"memory.json").write_text(json.dumps(manifest))


class Combat(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.log = self.root/"combat.jsonl"

    def invoke(self, *cmd, status=0):
        p = subprocess.run([binary, "warframe", "combat", *cmd], capture_output=True, timeout=6)
        self.assertEqual(p.returncode, status, p.stderr)
        if status:
            self.assertFalse(p.stdout)
            return p.stderr
        if "--events" in cmd:
            return [json.loads(row)["data"] for row in p.stdout.splitlines()]
        return json.loads(p.stdout)

    def start(self):
        capture(self.root)
        out = self.invoke("watch", self.log, "--seconds", "0.035", "--interval-ms", "10",
                          "--capture", self.root, "--owner", hex(owner), "--events")
        self.assertEqual(len(out), 1)
        self.assertEqual(out[0]["events"]["displays"], 0)
        self.assertEqual(self.log.stat().st_mode & 0o777, 0o600)
        saved = self.invoke("replay", self.log)
        self.assertTrue(saved["complete"])
        self.assertEqual(saved["recorded_summary"], out[0])
        self.invoke("watch", self.log, "--capture", self.root, status=1)
        return json.loads(self.log.read_bytes().splitlines()[0])

    def test_probe(self):
        for shift in [0, 0x100]:
            capture(self.root, shift)
            out = self.invoke("probe", "--capture", self.root)
            self.assertEqual(out["owner"], owner)
            self.assertEqual(out["layout"]["evidence"]["pool_initializer"], 0x4000+shift)
            self.assertEqual(out["slots"], 55)
            self.assertEqual(out["counter"], 999)
            self.assertEqual(out["discovery"]["matches"][0]["address"], owner)
        self.invoke("probe", "--capture", self.root, "--max-bytes", "32", status=1)
        self.invoke("probe", "--capture", self.root, "--range", f"{owner}:8")
        self.invoke("probe", "--capture", self.root, "--range", "invalid", status=2)
        self.invoke("watch", self.log, "--capture", self.root, "--seconds", "nan", status=2)

    def test_reject_unverified(self):
        for fault, reason in [("ambiguous", b"ambiguous"), ("mode", b"disagree"), ("stride", b"schema"),
                              ("labels", b"identity"), ("owners", b"pools disagree"), ("duplicate", b"ambiguous")]:
            with self.subTest(fault=fault):
                capture(self.root, fault=fault)
                self.assertIn(reason, self.invoke("probe", "--capture", self.root, status=1))
        self.invoke("probe", "--owner", hex(owner), "--capture", self.root)

    def test_display_evidence(self):
        for case in ("legacy", "guarded", "short", "scratch", "renamed", "decoy"):
            with self.subTest(case=case):
                capture(self.root, 0x100, case)
                result = self.invoke("probe", "--capture", self.root)
                self.assertEqual(result["layout"]["evidence"]["consumer"], 0x5700)
        for case in ("narrow", "different-test", "divergent", "reversed", "middle", "early", "outside",
                     "wrong-chain", "record-write", "cursor-write", "different-owner", "other-color",
                     "unreachable", "second-site", "second-owner"):
            with self.subTest(case=case):
                capture(self.root, fault=case)
                expected = b"ambiguous" if case.startswith("second") else b"missing damage consumer"
                self.assertIn(expected, self.invoke("probe", "--capture", self.root, status=1))

    def test_file_evidence_is_independent(self):
        exe = self.root/"Warframe.x64.exe"
        for fault, expected in [("guarded", "verified"), ("wrong-chain", "failed")]:
            exe.write_bytes(image(0, fault))
            raw = subprocess.check_output([binary, "compatibility", "warframe", "--exe", exe], timeout=6)
            rows = {r["id"]: r["state"] for r in json.loads(raw)["checks"]}
            self.assertEqual(rows["combat"], expected)
            self.assertEqual(rows["weapon"], "failed")

    def test_replay(self):
        first = self.start()
        source = first["data"]["source"]
        del source["layout"]  # Early v1 recordings predate layout metadata.
        (self.root/"Warframe.x64.exe").unlink()
        baseline = source["baseline"]
        self.assertEqual(baseline["records"][0]["displayed_amount"], 127)
        self.assertEqual(baseline["records"][0]["glyph_tokens"], ["Fire"])
        rows = [first]
        sample = copy.deepcopy(baseline)

        def add():
            rows.append(dict(kind="sample", unix_ms=12345, elapsed_us=len(rows)*50000,
                             data=dict(index=len(rows), snapshot=copy.deepcopy(sample))))

        sample["counter"] = 0
        add()  # The counter was published before the label.
        display = sample["records"][0]
        display.update(sequence=999, text="456<Impact><Slash>", critical_tier=-1)
        add()
        add()
        display["text"] = "1.2K"
        add()
        add()
        sample["counter"] = 56
        add()
        self.log.write_text("".join(json.dumps(row)+"\n" for row in rows)+'{"kind":')
        first_hit, change, gap, result = self.invoke("replay", self.log, "--events")
        self.assertEqual(first_hit["event"]["record"]["displayed_amount"], 456)
        self.assertEqual(first_hit["event"]["record"]["glyph_tokens"], ["Impact", "Slash"])
        self.assertEqual(change["event"]["kind"], "record_update")
        self.assertIsNone(change["event"]["record"]["displayed_amount"])
        self.assertEqual(change["event"]["ordinal"], first_hit["event"]["ordinal"])
        self.assertEqual(gap["event"]["sequence"], 0)
        self.assertFalse(result["complete"])
        self.assertEqual(result["events"], dict(displays=1, revisions=1, gaps=1))
        self.assertEqual(len(result["unsettled"]), 55)
        for field, value in [("counter", 1000), ("mode", 1), ("native", 7), ("records", [])]:
            invalid = copy.deepcopy(rows[1])
            invalid["data"]["snapshot"][field] = value
            self.log.write_text(json.dumps(first)+"\n"+json.dumps(invalid)+"\n")
            self.invoke("replay", self.log, status=1)
        self.log.write_text(json.dumps(first)+"\n"+(json.dumps(rows[1])+"\n")*2)
        self.invoke("replay", self.log, status=1)


if __name__ == "__main__":
    unittest.main()
