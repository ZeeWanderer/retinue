"""Synthetic resources, split tables, package revisions and decoder failures."""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest


binary = Path(sys.argv.pop(1)).resolve()


def row(name, offset, size, expanded=None, parent=0):
    return struct.pack("<q8xii4xi64s", offset, size, size if expanded is None else expanded,
                       parent, name.encode())


def block(data, length):
    return struct.pack(">II", 0x80000000 | len(data) << 2, length << 5 | 1) + data


class Packages(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.env = {**os.environ, "WFINSPECT_CACHE_DIR": directory.name,
                    "WFINSPECT_OODLE_COMMAND": str(self.root / "absent")}
        self.env.pop("WFINSPECT_OODLE_LIBRARY", None)

    def call(self, *words, code=0, exe=binary):
        result = subprocess.run([exe, "warframe", "cache", *words], env=self.env,
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, code, result)
        return result.stdout

    def install(self, data, *rows, split="B"):
        (self.root / f"{split}.Probe.toc").write_bytes(bytes(8) + b"".join(rows))
        (self.root / f"{split}.Probe.cache").write_bytes(data)

    def test_package_versions_and_splits(self):
        folder = row("Dir", -1, -1)
        self.install(b"oldnew", folder, row("File", 0, 3, parent=1), row("File", 3, 3, parent=1))
        self.install(b"hdr", folder, row("File", 0, 3, parent=1), split="H")
        self.assertEqual(json.loads(self.call("locate"))["directory"], str(self.root.resolve()))
        self.assertEqual(json.loads(self.call("packages"))["packages"], ["Probe"])
        paths = json.loads(self.call("paths", self.root, "Probe", "ir/F"))["paths"]
        self.assertEqual([p["split"] for p in paths], ["H", "B"])
        self.assertEqual(self.call("read", self.root, "Probe", "Dir/File"), b"new")
        self.assertEqual(self.call("read", self.root, "Probe", "/Dir/File", "h"), b"hdr")
        prefix = self.root / "out" / "item"
        outputs = json.loads(self.call("extract", self.root, "Probe", "Dir/File", prefix))
        self.assertEqual(len(outputs["resources"]), 2)
        self.assertEqual(prefix.with_suffix(".h.raw").read_bytes(), b"hdr")
        self.assertEqual(prefix.with_suffix(".b.raw").read_bytes(), b"new")

    def test_multi_block_and_lzf(self):
        # One literal 'a', then a five-byte copy at distance one.
        data = block(b"\x00a\x60\x00", 6) + block(b"bbb", 3)
        self.install(data, row("file", 0, len(data), 9))
        self.assertEqual(self.call("read", self.root, "Probe", "file"), b"aaaaaabbb")
        self.install(data, row("file", 0, len(data) - 1, 9))
        self.call("read", self.root, "Probe", "file", code=1)
        self.install(data, row("file", 0, len(data), 8))
        self.call("read", self.root, "Probe", "file", code=1)
        self.install(b"\x00z\x60\x00", row("file", 0, 4, 6))
        self.assertEqual(self.call("read", self.root, "Probe", "file"), b"zzzzzz")

    def test_partial_results(self):
        data = b"xxneedle-needle"
        self.install(data, row("First", 0, len(data)), row("Broken", len(data), 100),
                     row("Last", 2, 6), split="H")
        stream = self.call("find", self.root, "Probe", "needle", "--stream", code=1)
        records = [json.loads(line)["data"] for line in stream.splitlines()]
        self.assertEqual([records[i]["offset"] for i in [1, 2]], [2, 9])
        self.assertEqual(records[3]["kind"], "error")
        self.assertEqual(records[4], dict(matches=2, resources=2, errors=1, searched_bytes=15, truncated=True))
        result = json.loads(self.call("scan", self.root, "Probe", "0x6e:65 65-64_6c65",
                                      "--continue-on-error", "--split", "H", code=1))
        self.assertEqual(result["summary"]["matches"], 3)
        self.assertEqual(result["results"][-1]["resource"]["path"], "/Last")
        result = json.loads(self.call("find", self.root, "Probe", "needle", "--limit", "1"))
        self.assertEqual(result["summary"]["searched_bytes"], 8)
        result = json.loads(self.call("find", self.root, "Probe", "needle", "--path", "First",
                                      "--max-resource-bytes", "14", code=1))
        self.assertEqual(result["summary"]["errors"], 1)

    def test_invalid_tables(self):
        for entry in [b"partial", row("x", -2, 2), row("x", 0, 2, parent=1), row("a/b", 0, 1)]:
            self.install(b"data", entry)
            self.call("paths", self.root, "Probe", code=1)
        self.call("paths", self.root, "../Probe", code=1)
        self.call("read", self.root, "Probe", "file", "M", code=2)
        self.call("scan", self.root, "Probe", "a\u20ac", code=2)
        self.assertIn(b"retinue-inspect warframe cache paths", self.call("paths", "x", "Probe", "--help"))

    def test_bundled_decoder(self):
        self.env.pop("WFINSPECT_OODLE_COMMAND")
        self.env["PATH"] = ""
        self.assertEqual(Path(json.loads(self.call("decoder"))["source"]),
                         binary.parents[1] / "libexec" / "unoodle")
        # Synthetic Oodle memset quanta for the three codecs in our cache samples.
        data = b"".join(block(bytes((0x8c, codec, 7, 255, 255, codec)), 512)
                        for codec in (6, 10, 12))
        self.install(data, row("file", 0, len(data), 1536))
        self.assertEqual(self.call("read", self.root, "Probe", "file"),
                         b"\x06" * 512 + b"\x0a" * 512 + b"\x0c" * 512)
        self.install(data[:-1], row("file", 0, len(data) - 1, 1536))
        self.call("read", self.root, "Probe", "file", code=1)

    def test_relocatable_helper(self):
        target = self.root / "bin" / binary.name
        helper = self.root / "libexec" / "unoodle"
        target.parent.mkdir()
        helper.parent.mkdir()
        shutil.copy(binary, target)
        helper.write_text("#!/bin/sh\nprintf fake > \"$7\"\n")
        helper.chmod(0o755)
        self.assertIn("WFINSPECT_OODLE_COMMAND", json.loads(self.call("decoder", exe=target))["error"])
        self.env.pop("WFINSPECT_OODLE_COMMAND")
        self.assertEqual(json.loads(self.call("decoder", exe=target))["source"], str(helper.resolve()))
        self.install(b"\x8c\x01", row("file", 0, 2, 4))
        self.assertEqual(self.call("read", self.root, "Probe", "file", exe=target), b"fake")
        self.install(b"\x8c\x01", row("file", 0, 2, 5))
        self.call("read", self.root, "Probe", "file", exe=target, code=1)
        helper.chmod(0o644)
        self.assertIn("not executable", json.loads(self.call("decoder", exe=target))["error"])

    def test_helper_after_install_directory_exchange(self):
        current = self.root / "current"
        target = current / "bin" / binary.name
        target.parent.mkdir(parents=True)
        shutil.copy(binary, target)
        env = self.env.copy()
        env.pop("WFINSPECT_OODLE_COMMAND")
        env["PATH"] = str(target.parent)
        # Backpressure from the first resource holds the reader before its
        # first decoder lookup. No timer or test hook in the application.
        self.install(b"x" * 4096 + b"\x8c\x01", row("raw", 0, 4096), row("late", 4096, 2, 4))
        proc = subprocess.Popen([target, "warframe", "cache", "find", self.root,
                                 "Probe", "x", "--stream"], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, bufsize=0)
        with proc:
            start = json.loads(proc.stdout.readline())
            self.assertEqual(start["record"], "start")
            current.rename(self.root / "retired")
            helper = current / "libexec" / "unoodle"
            helper.parent.mkdir(parents=True)
            helper.write_text("#!/bin/sh\nprintf next > \"$7\"\n")
            helper.chmod(0o755)
            stream, err = proc.communicate(timeout=5)
        self.assertEqual(proc.returncode, 0, err)
        self.assertEqual(json.loads(stream.splitlines()[-1])["data"]["matches"], 4097)


unittest.main()
