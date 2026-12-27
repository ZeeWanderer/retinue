"""Warframe offline script workflows. No game, installation, or private data."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

binary = Path(sys.argv.pop(1)).resolve()
key = "d01b5cb5cff5"


def chunk(code=(0x10029,), atom=257):
    strings = b"\x02\x03abc\x01\xff"
    # One prototype, string and atom constants, no debug tables.
    header = b"\x09\x03" + strings + bytes((0, 1, 2, 0, 0, 0, 0, 0, len(code)))
    return (header + struct.pack(f"<{len(code)}I", *code)
            + bytes((3, 3, 1, 3, 2, 1)) + struct.pack("<I", atom) + bytes(6))


class Scripts(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.env = os.environ.copy()
        self.env.pop("WFINSPECT_LUAU_DECOMPILER", None)
        self.env["PATH"] = ""
        self.workspace = self.root / "history"

    def run_script(self, *args, stdin=b"", code=0):
        r = subprocess.run([binary, "warframe", "script", *args], input=stdin,
                           env=self.env, capture_output=True, timeout=10)
        self.assertEqual(r.returncode, code, (args, r.stderr))
        return r.stdout

    def data(self, *args, **kwargs):
        return json.loads(self.run_script(*args, **kwargs))

    def test_profiles(self):
        profiles = self.data("profiles")
        self.assertGreaterEqual(len(profiles), 2)
        for item in profiles:
            exported = self.data("profiles", item["id"])
            self.assertEqual(self.data("profiles", item["executable_sha256"]), exported)
            self.assertEqual(len(exported["mapping"]), item["mapped_opcodes"])
        features = self.data("features")["features"]
        for f in features.values():
            self.assertEqual(set(f), {"depends_on", "scripts", "native", "data", "properties"})
            self.assertLessEqual(set(f["depends_on"]), features.keys())
        self.run_script("profiles", "missing", code=1)

    def test_info_and_mapping(self):
        code = chunk((2, 0xabcdef29, 0x10029))
        opts = ("-", "--adapter", key)
        report = self.data("info", *opts, stdin=code)
        self.assertEqual(report["source"], {"kind": "stdin"})
        info = report["script"]
        self.assertEqual(info["strings"][1], {"index": 2, "bytes": [255], "text": None})
        self.assertEqual(info["atom_constants"][0]["value"], 257)
        self.assertEqual([v["raw"] for v in info["opcode_coverage"]], [2, 0x29])
        proto = info["prototypes"][0]
        self.assertEqual(proto["words"], [2, 0xabcdef29, 0x10029])
        self.assertIsNone(proto["uncertain_from_pc"])
        expected = bytearray(code)
        expected[proto["code_offset"]] = 8
        expected[proto["code_offset"] + 8] = 22
        self.assertEqual(self.run_script("normalize", *opts, stdin=code), expected)
        text = self.run_script("disassemble", *opts, stdin=code)
        self.assertIn(b"AUX=0xabcdef29", text)
        self.assertIn(b'{"string":{"bytes":[255]}}', text)
        self.assertIn(b"__wf_atom_00000101", text)
        self.assertEqual(self.run_script("read", "-", stdin=code), code)

    def test_truncated_and_unknown(self):
        for bad in [chunk((2,)), chunk((0xff,))]:
            args = ("-", "--adapter", key)
            proto = self.data("info", *args, stdin=bad)["script"]["prototypes"][0]
            self.assertEqual(proto["uncertain_from_pc"], 0)
            for action in ("disassemble", "normalize", "decompile"):
                self.assertFalse(self.run_script(action, *args, stdin=bad, code=1))
        for bad in [chunk() + b"x", b"\x09\x03" + b"\xff" * 11, chunk()[:-1], b""]:
            self.run_script("info", "-", "--adapter", key, stdin=bad, code=1)
        self.run_script("info", "-", "--cache", ".", "x", "y", code=2)
        self.run_script("read", "--snapshot", "w", "n", code=2)
        self.run_script("read", code=2)

    def test_profile_validation(self):
        p = self.data("profiles", key)
        path = self.root / "candidate.json"
        p["symbols"] = {"257": "example"}
        path.write_text(json.dumps(p))
        self.assertIn(b"= example", self.run_script("disassemble", "-", "--profile", path, stdin=chunk()))
        for edit in ({"symbols": {"1": "x"}}, {"symbols": {"2": "x="}},
                     {"mapping": p["mapping"] * 2}, {"schema": 2},
                     {"mapping": [{**p["mapping"][0], "has_aux": True}]}):
            path.write_text(json.dumps({**p, **edit}))
            self.run_script("info", "-", "--profile", path, stdin=chunk(), code=1)

    def test_helper_protocol(self):
        args = ("decompile", "-", "--adapter", key)
        source = self.run_script(*args, stdin=chunk())
        self.assertTrue(source.startswith(b"-- Warframe Luau v9 adapter " + key.encode()))
        self.assertIn(b"1 unresolved atom", source)
        helper = self.root / "tool"
        self.env["WFINSPECT_LUAU_DECOMPILER"] = str(helper)
        for tool, protocol, ok, code in (("wrong", 1, True, 1), ("wf-luau-decompiler", 2, True, 1),
                                         ("wf-luau-decompiler", 1, False, 1), ("wf-luau-decompiler", 1, True, 0)):
            report = json.dumps({"protocol": protocol, "tool": tool, "ok": ok})
            helper.write_text(f"#!/bin/sh\necho source\necho note >&2\necho '{report}' >&2\n")
            helper.chmod(0o755)
            result = self.run_script(*args, stdin=chunk(), code=code)
            self.assertEqual(result.endswith(b"source\n"), not code)

    def test_immutable_import(self):
        (self.root / "a").write_bytes(chunk())
        manifest = self.root / "manifest.json"
        p = self.data("profiles", key)
        manifest.write_text(json.dumps({"profile": p, "scripts": {"/a.lua": "a", "/b.lua": "a"}}))
        w = self.workspace
        first = self.data("import", w, "first", manifest)
        self.assertEqual(first["scripts"], 2)
        self.assertEqual(first["undecoded"], 0)
        self.assertEqual(self.data("snapshots", w), [first])
        self.run_script("import", w, "first", manifest, code=1)
        self.run_script("import", w, "../outside", manifest, code=1)
        with (w / ".lock").open("rb") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            self.run_script("import", w, "busy", manifest, code=1)
        self.assertEqual(list(self.data("show", w, "first", "--path", "a.lua")["scripts"]), ["/a.lua"])
        args = ("--snapshot", w, "first", "/a.lua")
        self.assertEqual(self.run_script("read", *args), chunk())
        self.assertEqual(self.data("info", *args)["script"]["adapter"], key)
        manifest.write_text(json.dumps({**p, "executable_sha256": "0" * 64}))
        self.run_script("info", *args, "--profile", manifest, code=1)
        blob, = (w / "blobs").iterdir()
        self.assertEqual(blob.name, hashlib.sha256(chunk()).hexdigest())
        blob.write_bytes(bytes(len(chunk())))
        self.run_script("read", *args, code=1)

    def test_cache_capture_and_partial(self):
        cache = self.root / "cache"
        cache.mkdir()
        exe = self.root / "exe"
        exe.write_bytes(b"unknown-build")
        code = chunk()
        row = struct.pack("<q8xii4xi64s", 0, len(code), len(code), 0, b"file.lua")
        (cache / "B.Fake.toc").write_bytes(bytes(8) + row)
        (cache / "B.Fake.cache").write_bytes(code)
        args = ("--cache", cache, "Fake", "/file.lua")
        self.assertEqual(self.run_script("read", *args), code)
        self.assertEqual(self.data("info", *args, "--adapter", key)["source"]["split"], "B")
        opts = ("--cache", cache, "--package", "Fake", "--executable", exe)
        first = self.data("snapshot", self.workspace, "first", *opts)
        self.assertEqual(first["profile_status"], "unmapped")
        self.assertEqual(first["executable_sha256"], hashlib.sha256(exe.read_bytes()).hexdigest())
        self.assertEqual(first["undecoded"], 1)
        filename = self.root / "script.json"
        p = self.data("profiles", key)
        filename.write_text(json.dumps(p))
        self.run_script("snapshot", self.workspace, "next", *opts, "--profile", filename, code=1)
        p["executable_sha256"] = first["executable_sha256"]
        filename.write_text(json.dumps(p))
        second = self.data("snapshot", self.workspace, "next", *opts, "--profile", filename,
                           "--package", "Missing", code=1)
        self.assertEqual(second["undecoded"], 0)
        self.assertIn("package:Missing", second["extraction_errors"])
        self.assertEqual(len(self.data("snapshots", self.workspace)), 2)

    def test_coverage_and_inference(self):
        workspace = self.workspace
        manifest = self.root / "files.json"
        source = self.root / "script"
        output = self.root / "candidate" / "profile.json"
        profile = self.data("profiles", key)

        def save(name, words, atom):
            source.write_bytes(chunk(words, atom))
            manifest.write_text(json.dumps({"profile": profile, "scripts": {"/file.lua": "script"}}))
            self.run_script("import", workspace, name, manifest)

        profile["symbols"] = {"257": "label"}
        save("baseline", (0x10029,) * 8, 257)
        full = self.data("coverage", workspace, "baseline")
        self.assertEqual(full["opcodes"]["0x29"]["count"], 8)
        self.assertEqual(full["atoms"]["0x00000101"]["name"], "label")
        digest = hashlib.sha256(json.dumps(profile, sort_keys=True, separators=(",", ":")).encode())
        self.assertEqual(full["profile_sha256"], digest.hexdigest())
        profile.update(mapping=[], status="unmapped", symbols={}, executable_sha256="a" * 64)
        save("next", (0x100ff,) * 8, 258)
        before = self.data("coverage", workspace, "next")
        self.assertEqual(before["fully_decoded"], 0)
        self.assertFalse(before["opcodes"])
        self.assertIn("/file.lua", before["incomplete"])
        infer = ("infer", workspace, "baseline", "next", "--output-profile", output)
        result = self.data(*infer)
        self.assertEqual(result["matched_bodies"], 1)
        self.assertEqual(result["atom_candidates"]["258"]["suggested_name"], "label")
        self.assertEqual(result["profile"], json.loads(output.read_text()))
        self.assertEqual(result["profile"]["status"], "candidate")
        self.assertEqual(self.data("coverage", workspace, "next", "--profile", output)["fully_decoded"], 1)
        self.assertEqual(self.data("coverage", workspace, "next"), before)
        self.run_script(*infer, code=1)
        save("conflict", (0x100fe, 0x100ff) * 4, 258)
        target = self.root / "bad"
        report = self.data("infer", workspace, "baseline", "conflict", "--output-profile", target, code=1)
        self.assertTrue(report["conflicts"])
        self.assertFalse(target.exists())

    def test_partial_coverage_preserves_first_unknown(self):
        source = self.root / "script"
        source.write_bytes(chunk((0x10029, 0xff, 0x10029)))
        manifest = self.root / "manifest"
        manifest.write_text(json.dumps({"profile": self.data("profiles", key), "scripts": {"/x": "script"}}))
        self.run_script("import", self.workspace, "partial", manifest)
        result = self.data("coverage", self.workspace, "partial")
        self.assertEqual(result["opcodes"]["0x29"]["count"], 1)
        self.assertIn("PC 1", result["incomplete"]["/x"][0])

    def save(self, name, profile, data):
        (self.root / "script").write_bytes(data)
        manifest = self.root / "files.json"
        manifest.write_text(json.dumps({"profile": profile, "scripts": {"/x.lua": "script"}}))
        self.run_script("import", self.workspace, name, manifest)

    def test_compare_classification_and_review(self):
        profile = self.data("profiles", key)
        self.save("base", profile, chunk())
        manifest = self.root / "features"
        features = {"core": {"scripts": ["/x.lua"]}, "page": {"depends_on": ["core"]}}
        manifest.write_text(json.dumps(dict(schema=1, features=features)))
        args = ("--features", manifest, "--check")
        base = ("compare", self.workspace, "base")
        self.assertEqual(self.data(*base, "base", *args)["summary"], {"unchanged": 1})
        self.save("atom", profile, chunk(atom=258))
        report = self.data(*base, "atom", *args, code=1)
        self.assertEqual(report["summary"], {"atom_rebinding_review": 1})
        self.assertTrue(report["scripts"]["/x.lua"]["prototype_matches"][0]["atoms_changed"])
        self.assertEqual(report["features"]["page"]["dependency_review"], ["core"])
        self.save("changed", profile, chunk((0x20029,)))
        self.assertEqual(self.data(*base, "changed", *args, code=1)["summary"],
                         {"code_or_constants_changed_review": 1})
        mapping = next(op for op in profile["mapping"] if op["raw"] == 0x29)
        mapping["raw"] = 255
        self.save("remapped", profile, chunk((0x100ff,)))
        self.assertEqual(self.data(*base, "remapped", *args)["summary"], {"opcode_encoding_only": 1})
        features["core"]["depends_on"] = ["page"]
        manifest.write_text(json.dumps(dict(schema=1, features=features)))
        self.run_script(*base, "base", *args, code=1)

    def test_evidence_identity_coverage_and_inheritance(self):
        profile = self.data("profiles", key)
        sha = profile["executable_sha256"]
        for name in ["base", "next"]:
            self.save(name, profile, chunk())
        package = self.root / "Packages.bin"
        package.write_bytes(b"packages")
        digest = hashlib.sha256(package.read_bytes()).hexdigest()
        path = self.root / "bindings"
        binding = dict(schema=1, executable_sha256=sha, packages=package.name, properties=["props"],
                       native={"first": dict(report="native", query=0)})
        path.write_text(json.dumps(binding))
        args = ("evidence", self.workspace)
        props = dict(version=46, stats={"aligned": True}, packages_sha256=digest, decoder_sha256="b" * 64,
                     duplicate_paths=[], requested=["/child"],
                     types={"/child": dict(parent="/parent", ownText=None),
                            "/parent": dict(parent="", ownText="Script=x.lua")})
        (self.root / "props").write_text(json.dumps(props))
        native = {"schema": "wfinspect.ghidra-report", "schema_version": 1,
                  "producer": {"name": "ExportWfinspectReport", "version": 1},
                  "program": dict(name="test", path="/test", format="ELF", sha256="0" * 64,
                                  image_base="400000", language="x86:LE:64:default", compiler="gcc"),
                  "queries": [dict(kind="function", entry="abc", found=True, instructions_truncated=False,
                                   instructions=[dict(text="ret", address="abc")])]}
        (self.root / "native").write_text(json.dumps(native))
        self.run_script(*args, "base", path, code=1)
        native["program"]["sha256"] = sha
        (self.root / "native").write_text(json.dumps(native))
        self.assertEqual(self.data(*args, "base", path)["properties"], 2)
        self.run_script(*args, "base", path, code=1)
        props["types"]["/parent"]["ownText"] = "Variant=2"
        (self.root / "props").write_text(json.dumps(props))
        self.assertEqual(self.data(*args, "next", path)["native"], 1)
        manifest = self.root / "features"
        manifest.write_text(json.dumps({"schema": 1, "features": {"core": {"properties": ["/child"],
                                                                           "native": ["first"]}}}))
        report = self.data("compare", self.workspace, "base", "next", "--features", manifest, "--check", code=1)
        impact = report["features"]["core"]
        self.assertTrue(impact["changed"])
        self.assertEqual(impact["native"]["first"], "unchanged")
        self.assertEqual(impact["properties"]["/child"]["status"], "record_or_parent_changed_review")
        self.assertEqual(impact["properties"]["/child"]["before"]["script_candidates"], ["/x.lua"])


unittest.main()
