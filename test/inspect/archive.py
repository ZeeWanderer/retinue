"""Offline inspector reports, option handling and shell entry points."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


binary = Path(sys.argv.pop(1)).resolve()
identity = "d01b5cb5cff51afc5ffb7d3af051674aafa84000bee764780ff71d9d073cad93"


class Archive(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "sample file.json"
        self.report = {
            "schema": "wfinspect.ghidra-report", "schema_version": 1,
            "producer": {"name": "ExportWfinspectReport", "version": 1},
            "program": dict(name="test", path="/test", format="ELF", sha256=identity.upper(),
                            image_base="400000", language="x86:LE:64:default", compiler="gcc"),
            "queries": [dict(kind="string", input="test", matches=[1, 3]),
                        dict(kind="string", input=None), dict(other="test")],
        }
        self.write()

    def write(self):
        self.path.write_text(json.dumps(self.report))

    def call(self, *args, code=0):
        result = subprocess.run([binary, *args], capture_output=True, text=True, timeout=3,
                                env={**os.environ, "RETINUE_SERVICE_SOCKET": "/absent/daemon.sock"})
        self.assertEqual(result.returncode, code, result)
        return result.stdout

    def test_reports(self):
        summary = json.loads(self.call("native", "report", "verify", self.path, "--sha256", identity))
        self.assertNotIn("adapter", summary)
        self.assertEqual(summary["program"]["sha256"], identity)
        self.assertEqual(summary["query_count"], 3)
        self.assertEqual(summary["query_kinds"], {"string": 2, "unknown": 1})
        listed = json.loads(self.call("native", "report", "list", self.path))
        self.assertEqual(listed["queries"], [dict(index=0, kind="string", input="test"),
                                             dict(index=1, kind="string", input=None),
                                             dict(index=2, kind="unknown")])
        result = json.loads(self.call("native", "report", "get", self.path, "0"))
        self.assertEqual(result, dict(report=summary, index=0, query=self.report["queries"][0]))

    def test_adapter_scope(self):
        short = identity[:12]
        self.call("native", "report", "verify", self.path, "--sha256", short, code=1)
        self.call("native", "report", "verify", self.path, "--sha256", "0" * 64, code=1)
        for scope in ("warframe", "game"):
            report = json.loads(self.call(scope, "report", "verify", self.path, "--adapter", short))
            self.assertEqual(report["adapter"], dict(status="supported", id=short))
        self.report["program"]["sha256"] = "0" * 64
        self.write()
        report = json.loads(self.call("warframe", "report", "verify", self.path))
        self.assertEqual(report["adapter"]["status"], "unknown_build")

    def test_invalid_reports_and_indexes(self):
        self.call("native", "report", "get", self.path, "3", code=1)
        self.call("native", "report", "get", self.path, "1x", code=2)
        self.call("native", "report", "get", self.path, code=2)
        for replacement in [dict(schema_version=2), dict(queries={}), dict(producer={}),
                            dict(program={}), dict(program=self.report["program"] | {"sha256": "z" * 64})]:
            self.path.write_text(json.dumps(self.report | replacement))
            self.call("native", "report", "verify", self.path, code=1)
        with self.path.open("wb") as stream:
            stream.truncate((256 << 20) + 1)
        self.call("native", "report", "verify", self.path, code=1)

    def test_help_and_errors(self):
        self.assertIn("warframe", self.call("--help"))
        self.assertIn("retinue-inspect native report get", self.call("native", "report", "get", "help"))
        help_text = self.call("daemon", "subscribe", "--help")
        for word in ("retinue-inspect daemon subscribe", "--limit", "--game", "player", "--view"):
            self.assertIn(word, help_text)
        self.call("daemon", "get", code=2)
        self.call("daemon", "subscribe", "session", "--seconds", "nan", code=2)
        self.call("daemon", "subscribe", "player", "--limit", "0", code=2)
        self.call("daemon", "subscribe", "player", "--view", "raw", code=2)
        self.call("daemon", "subscribe", "player", "--view", "hud", "--game", "poe2", code=2)
        self.call("daemon", "subscribe", "foundry", "--view", "full", code=2)
        self.call("daemon", "status", "--limit", "3", code=2)
        self.call("daemon", "status", "--game", "poe2", "--game", "warframe", code=2)
        self.call("daemon", "status", "--unknown", code=2)
        self.call("completion", "missing", code=2)

    def test_shell_completion(self):
        for shell in ["fish", "zsh", "elvish", "powershell"]:
            text = self.call("completion", shell)
            self.assertIn(binary.name, text)
            self.assertNotIn("@command@", text)
        result = subprocess.run(["bash", "-c", self.call("completion", "bash") + """
COMP_WORDS=("$1" daemon sub)
COMP_CWORD=2
_retinue_inspect
printf "%s\\n" "${COMPREPLY[@]}"
""", "bash", binary], text=True, check=True, capture_output=True, timeout=3)
        self.assertIn("subscribe", result.stdout.splitlines())


unittest.main()
