"""Response inspection using a controlled process and synthetic queue."""
import ctypes
from hashlib import sha256
import json
import mmap
import os
from pathlib import Path
import select
from struct import pack, pack_into
import subprocess
import sys
import tempfile
import unittest

from pe_fixture import image

initial = b'{"LastInventorySync":"first","Suits":[]}'
updated = b'{"LastInventorySync":"other","Suits":[]}'


def executable(shift):
    data = image((0x1200+shift, 0x1400+shift))
    code = (bytes.fromhex("48 8b d9 48 8b 0d") + pack("<i", 0x3000-0x100a)
            + bytes.fromhex("48 85 c9 74 08 48 8b d3 e8") + pack("<i", 0x1200-0x1017))
    data[0x1000+shift:0x1000+shift+len(code)] = code
    queue = bytes.fromhex("""
        4c 8b e9 90 4d 8b 8d 58 00 00 00 4d 85 c9 0f 84 00 00 00 00
        4d 8b 85 50 00 00 00 49 8b 85 48 00 00 00 49 8b c8 49 8b bd 40 00 00 00
        48 ff c8 48 d1 e9 48 23 c8 49 8b c0 83 e0 01 48 8b 3c cf 48 8b 3c c7
        49 8d 41 ff 49 89 85 58 00 00 00 48 85 c0 75 05 45 33 c0 eb 03 49 ff c0
        48 8b cb 4d 89 85 50 00 00 00 e8 00 00 00 00 49 8d 8d 20 00 00 00
        e8 00 00 00 00 4c 8d 67 08 49 8b 44 24 30 4d 8d 44 24 10 41 0f b6 54 24 08
        49 8d 4c 24 30 ff 50 08
    """)
    data[0x1200+shift:0x1400+shift] = (queue + b"\xc3").ljust(0x200, b"\x90")
    # The empty queue goes to the return, after the last callback.
    pack_into("<i", data, 0x1210+shift, len(queue)-20)
    return data


def child(path, shift, mode, control):
    with open(path, "rb") as f:
        mapped = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_COPY)
    first, second = initial, updated
    if mode == "stock":
        # Larger than a single publication. Only the final material changes.
        items = [{"ItemType": f"ingredient{i:04}", "ItemCount": 1} for i in range(3000)]
        def sample(sync, count):
            recipe = {"ItemType": "ingredient2999", "ItemCount": count}
            return json.dumps(dict(LastInventorySync=sync, MiscItems=items, Recipes=[recipe])).encode()
        first, second = sample("first", 1), sample("other", 2)
    data = bytearray(0x1000 + max(len(first), len(second)))
    heap = ctypes.addressof(ctypes.c_char.from_buffer(data))
    pack_into("<Q", mapped, 0x3000+shift, heap)
    for at, target in [(0x40, 0x100), (0x100, 0x200), (0x200, 0x300), (0x318, 0x500), (0x500, 0x600)]:
        pack_into("<Q", data, at, heap+target)
    if mode in ("idle", "fault"):
        pack_into("<Q", data, 0x318, int(mode == "fault"))
    at = 0x500 if mode == "direct" else 0x600
    data[at:at+len(first)] = first
    print("ready", flush=True)
    if os.read(control, 1):
        data[at:at+len(second)] = second
        if mode == "inventory" and os.read(control, 1):
            pack_into("<Q", data, 0x318, 0)
            Path(path).with_suffix(".idle").touch()
    sys.stdin.read()


def parent(binary, path, shift, mode, *args):
    # Keep the child alive exactly until Inspect exits, independently of
    # the test controller sending a change after the sampler is ready.
    control = os.dup(0)
    p = subprocess.Popen([path, "-B", __file__, "child", path, shift, mode, str(control)],
                         executable=sys.executable, pass_fds=(control,),
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    assert p.stdout.readline() == b"ready\n"
    os.set_inheritable(p.stdin.fileno(), True)
    os.execv(binary, [binary, "warframe", "gep", *args, "--pid", str(p.pid)])


class Gep(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name)/"Warframe.x64.exe"

    def run_reader(self, *args, shift=0, mode="indirect", change=False, failure=False):
        self.game.write_bytes(executable(shift))
        cmd = [sys.executable, "-B", __file__, "parent", binary, self.game, str(shift), mode, *args]
        with subprocess.Popen(cmd, stdout=subprocess.PIPE, stdin=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            start = b""
            if change:
                self.assertTrue(select.select([p.stdout], [], [], 4)[0])
                start = p.stdout.readline()
            data, err = p.communicate(b"x" if change else b"", timeout=5)
            self.assertEqual(p.returncode, int(failure), err)
        self.assertNotIn(b"LastInventorySync", start+data+err)
        if failure:
            self.assertFalse(data)
            return err
        if args[0] == "state":
            return [json.loads(data)]
        return [json.loads(line) for line in (start+data).splitlines()]

    def test_state(self):
        for mode in ("indirect", "direct"):
            state, = self.run_reader("state", mode=mode, shift=0x80)
            self.assertEqual(state["account_seed"]["status"], "unavailable")
            payload, = state["payloads"]
            self.assertEqual(payload["source"], mode)
            self.assertTrue(payload["contains_inventory"])
            self.assertEqual(payload["sha256"], sha256(initial).hexdigest())
            self.assertNotIn("file", payload)
        for mode in ("idle", "fault"):
            state, = self.run_reader("state", mode=mode)
            self.assertEqual(state["payloads"], [])
            self.assertEqual("response_error" in state, mode == "fault")

    def test_private_evidence(self):
        directory = self.game.parent/"evidence"
        args = ("state", "--payload-dir", directory)
        state, = self.run_reader(*args)
        path = directory/(sha256(initial).hexdigest()+".bin")
        self.assertEqual(state["payloads"][0]["file"], str(path))
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.assertEqual(path.read_bytes(), initial)
        self.run_reader(*args)
        path.chmod(0o644)
        self.run_reader(*args, failure=True)
        path.chmod(0o600)
        path.write_bytes(updated)
        self.run_reader(*args, failure=True)
        self.assertEqual(path.read_bytes(), updated)
        other = directory/"other"
        path.rename(other)
        other.write_bytes(initial)
        path.symlink_to(other)
        self.run_reader(*args, failure=True)

    def test_watch(self):
        start, event, end = self.run_reader("watch", "--limit", "1", "--seconds", "2", change=True)
        self.assertEqual([r["record"] for r in (start, event, end)], ["start", "payload", "summary"])
        self.assertEqual(event["stream"], "game.gep")
        self.assertEqual(event["data"]["sha256"], sha256(updated).hexdigest())
        self.assertEqual(end["data"]["events"], 1)
        stats = end["data"]["sampling"]
        self.assertEqual(stats["decoded_sequence"], 1)
        self.assertEqual(stats["queue"]["dropped_items"], 0)
        self.assertEqual(stats["read_errors"], 0)

    def test_watch_quiet(self):
        for mode in ("indirect", "fault"):
            start, end = self.run_reader("watch", "--seconds", "0.04", mode=mode)
            self.assertEqual(end["data"]["events"], 0)
            self.assertEqual(end["data"]["sampling"]["read_errors"] > 0, mode == "fault")

    def test_invalid_options(self):
        for option, value in [("--seconds", "nan"), ("--seconds", "301"), ("--limit", "0")]:
            p = subprocess.run([binary, "game", "gep", "watch", option, value], capture_output=True)
            self.assertEqual(p.returncode, 2)


if __name__ == "__main__":
    if sys.argv[1] == "child":
        child(sys.argv[2], int(sys.argv[3]), sys.argv[4], int(sys.argv[5]))
    elif sys.argv[1] == "parent":
        parent(*sys.argv[2:])
    else:
        binary = sys.argv.pop(1)
        unittest.main()
