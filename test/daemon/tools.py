"""Terminal and MCP operations against the service and a deliberately faulty peer."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import sqlite3
import struct
import subprocess
import sys
import time
import unittest

import notifications as n
from foundry import attach, observe

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "inspect"))
from compatibility import image


def remote(peer):
    size, = struct.unpack("!I", n.read_exact(peer, 4))
    return n.protocol("decode", "Request", n.read_exact(peer, size)).decode()


def respond(peer, body):
    data = n.protocol("encode", "Response", body.encode())
    peer.sendall(struct.pack("!I", len(data)) + data)


class Tools(n.Harness, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.env = dict(os.environ, HOME=str(self.root), XDG_STATE_HOME=str(self.root / "state"),
                        XDG_CACHE_HOME=str(self.root / "cache"), RETINUE_SERVICE_SOCKET=self.path)
        self.peer = str(self.root / "fake.sock")

    def terminal(self, *args, code=0):
        result = subprocess.run([n.client, "--json", *args], capture_output=True, env=self.env, timeout=5)
        self.assertEqual(result.returncode, code, result.stderr)
        return json.loads(result.stdout)

    def process(self, *words):
        task = subprocess.Popen([n.client, *words], env=self.env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
        def close():
            if task.poll() is None:
                task.terminate()
            task.communicate(timeout=3)
        self.addCleanup(close)
        return task

    def listen(self):
        listener = socket.socket(socket.AF_UNIX)
        self.addCleanup(listener.close)
        listener.bind(self.peer)
        listener.settimeout(4)
        listener.listen(2)
        return listener

    def test_lifetime_requires_a_managed_worker_and_an_unattached_connection(self):
        self.assertNotIn("lifetime", self.terminal("service", "status"))
        for action in [("resident",), ("default",), ("idle", "10")]:
            result = subprocess.run([n.client, "service", "lifetime", *action],
                                    capture_output=True, env=self.env, timeout=5)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"lifetime changes require a managed daemon", result.stderr)
        for invalid in ["0", "1.5", "3s", "4294967296"]:
            result = subprocess.run([n.client, "service", "lifetime", "idle", invalid],
                                    capture_output=True, env=self.env, timeout=5)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"positive whole number", result.stderr)
        game, desktop = self.connect(), self.connect()
        attach(game)
        self.assertIn("desktop_lease", self.query("attach_desktop {}", desktop))
        for attached in [game, desktop]:
            self.assertIn("CONFLICT", self.query("set_lifetime { idle_seconds: 0 }", attached))

    def test_catalog_offline_and_query_continuation(self):
        self.stop()
        data = self.terminal("warframe", "datasets")["datasets"]
        self.assertTrue({"codex", "items", "enemies", "drops"}.issubset({row["name"] for row in data}))
        self.assertEqual(len({row["name"] for row in data}), len(data))
        for row in data:
            self.assertEqual(row, self.terminal("warframe", "datasets", row["name"]))
        self.assertEqual([r["name"] for r in data if r["name"] == "recipes" and not r["personal"]], ["recipes"])
        self.assertTrue(self.terminal("warframe", "datasets", "arsenal")["personal"])
        tables = {row["name"]: {f["name"]: f["colon"] for f in row["fields"]} for row in data}
        self.assertEqual(tables["mods"]["compat"], "contains")
        self.assertEqual(tables["mods"]["type"], "equals")
        self.assertEqual(tables["player"]["typed"], "contains")
        self.assertEqual(tables["player"]["collection"], "equals")
        self.assertEqual(tables["world"]["data"], "contains")
        for flag in ("--fields", "--order"):
            result = subprocess.run([n.client, "warframe", "query", "recipes", flag, "typo"],
                                    capture_output=True, env=self.env, timeout=3)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"unknown", result.stderr)
        self.start()
        owner = self.connect()
        attach(owner)
        items = [(f"item-{i}", i) for i in range(802)]
        self.assertIn("stock_receipt", observe(owner, 1, items))
        page = self.terminal("warframe", "query", "inventory", "owned>1", "--fields", "owned,item",
                             "--order", "owned", "--desc", "--limit", "712")
        self.assertEqual(page["total"], 800)
        self.assertEqual(page["fields"], ["owned", "item"])
        self.assertEqual([row["owned"] for row in page["rows"]], list(range(801, 89, -1)))
        self.assertEqual(self.terminal("warframe", "query", "inventory", "owned=0")["rows"][0]["owned"], 0)

    def test_service_and_diagnostics_preserve_evidence(self):
        first = self.terminal("service", "status")
        self.assertEqual(first["games"], [])
        owner = self.connect()
        attach(owner)
        self.assertEqual(self.terminal("service", "status")["games"], ["warframe"])
        self.assertNotIn("checks", self.terminal("warframe", "status"))
        self.query('report_health {build:"a" checks {name:"missing" passed:false} checks {name:"quiet"}}', owner)
        self.assertEqual([x["passed"] for x in self.terminal("warframe", "status")["checks"]], [False, None])
        issue = self.terminal("warframe", "incidents")["issues"][0]
        self.assertEqual(issue["name"], "missing")
        stamp = time.strftime("%Y-%m-%d %H:%M:%S %z", time.localtime(issue["last"]))
        detail = f"a; 1 report; last {stamp}"
        text = subprocess.check_output([n.client, "warframe", "incidents"], env=self.env, text=True, timeout=5)
        self.assertEqual(text.strip(), f"missing: {detail}")
        self.stop()
        result = self.terminal("warframe", "doctor", code=1)
        sources = {r["source"]: r["state"] for r in result["checks"]}
        self.assertEqual(sources, dict(files="unknown", service="fail", session="unknown", history="unknown"))
        self.start()
        self.assertNotEqual(first["epoch"], self.terminal("service", "status")["epoch"])
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertIn(("history", "fail", "missing"), [(r["source"], r["state"], r["name"]) for r in rows])
        self.assertEqual(next(r["detail"] for r in rows if r["name"] == "missing"), detail)
        self.assertNotIn("reported", [r["source"] for r in rows])

    def test_managed_doctor_with_service_unavailable(self):
        peer = self.connect()
        attach(peer)
        self.query('report_health {build:"a" checks {name:"missing" passed:false}}', peer)
        self.stop()
        self.env.update(XDG_DATA_HOME=str(self.root / "data"), XDG_RUNTIME_DIR=str(self.root),
                        DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(self.root / "absent"))
        del self.env["RETINUE_SERVICE_SOCKET"]
        store = self.root / "data/retinue/daemon/state.db"
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertIn(("stored", "unknown"), [(r["source"], r["state"]) for r in rows])
        self.assertFalse(store.parent.exists())

        location = self.root / "storage"
        location.mkdir()
        base = self.root / "data"
        base.mkdir(exist_ok=True)
        (base / "retinue").symlink_to(location, target_is_directory=True)
        store.parent.mkdir(mode=0o700)
        shutil.copyfile(self.db, store)
        before = store.read_bytes()
        [issue] = self.terminal("warframe", "incidents", "--history")["issues"]
        self.assertEqual(issue["name"], "missing")
        self.assertFalse(issue["resolved"])
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertIn(("stored", "fail", "missing"), [(r["source"], r["state"], r["name"]) for r in rows])
        rows = self.terminal("--socket", self.peer, "warframe", "doctor", code=1)["checks"]
        self.assertNotIn("stored", [r["source"] for r in rows])
        self.assertNotIn("missing", [r["name"] for r in rows])

        exe = self.root / "PathOfExileSteam.exe"
        data = image()
        exe.write_bytes(data)
        last = self.root / "state/retinue/games/poe2/last-executable"
        last.parent.mkdir(parents=True, exist_ok=True)
        last.write_text(str(exe))
        result = self.terminal("poe2", "doctor", code=1)
        self.assertEqual(result["installation"]["sha256"], hashlib.sha256(data).hexdigest())
        self.assertRegex(result["installation"]["analyzer_build_id"], "^[0-9a-f]+$")
        self.assertIn(("stored", "ok"), [(r["source"], r["state"]) for r in result["checks"]])
        self.assertIn(("files", "ok"), [(r["source"], r["state"]) for r in result["checks"]])
        self.assertEqual(store.read_bytes(), before)
        original = store.rename(store.with_suffix(".original"))
        store.symlink_to(original)
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertNotIn("missing", [r["name"] for r in rows])
        self.assertIn(("stored", "fail"), [(r["source"], r["state"]) for r in rows])
        store.unlink()
        old = sqlite3.connect(store)
        old.execute("PRAGMA user_version=2")
        old.close()
        before = store.read_bytes()
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertIn(("stored", "unknown"), [(r["source"], r["state"]) for r in rows])
        self.assertEqual(store.read_bytes(), before)
        store.parent.chmod(0o755)
        rows = self.terminal("warframe", "doctor", code=1)["checks"]
        self.assertNotIn("missing", [r["name"] for r in rows])
        self.assertIn(("stored", "fail"), [(r["source"], r["state"]) for r in rows])

    def test_control_and_doctor(self):
        owner = self.connect()
        lease = attach(owner, game="POE2").split("{", 1)[1].split("}", 1)[0]
        for command, verb in [(["hud", "show"], "HUD_SHOW"), (["overlay", "hide"], "OVERLAY_HIDE"),
                              (["doctor"], "REFRESH_STATUS")]:
            with self.connect() as reader:
                reader.sendall(n.encode(f"watch_command {{owner {{ {lease} }} }}"))
                task = self.process("--json", "poe2", *command)
                request = n.receive(reader)
                self.assertIn(verb, request)
                ticket = re.search(r"ticket: (\d+)", request).group(1)
                if verb == "REFRESH_STATUS":
                    self.query('report_health {build:"now" checks {name:"inventory" passed:true}}', owner)
                self.query(f'command_result {{ticket:{ticket} applied:true detail:"ok"}}', owner)
                output = json.loads(n.line(task.stdout))
                self.assertEqual(task.wait(timeout=2), 0)
                if verb == "REFRESH_STATUS":
                    self.assertIn(dict(state="ok", name="inventory", source="reported", detail=""), output["checks"])
                else:
                    self.assertTrue(output["applied"])

    def test_capture_is_armed_or_cancelled_by_the_game_owner(self):
        owner = self.connect()
        lease = attach(owner).split("{", 1)[1].split("}", 1)[0]
        for command, action in [(["rewards", "--timeout", "42"], "CAPTURE_REWARDS"),
                                (["--cancel"], "CANCEL_CAPTURE")]:
            with self.connect() as listener:
                listener.sendall(n.encode(f"watch_command {{owner {{ {lease} }} }}"))
                self.assertIn("service_status", self.query("read_service {}"))
                task = self.process("--json", "warframe", "capture-rewards", *command)
                request = n.receive(listener)
                self.assertIn(action, request)
                if action == "CAPTURE_REWARDS":
                    self.assertIn(str(Path.cwd() / "rewards"), request)
                    self.assertIn("timeout_ms: 42000", request)
                ticket = re.search(r"ticket: (\d+)", request)[1]
                self.query(f'command_result {{ticket:{ticket} applied:true detail:"accepted"}}', owner)
                self.assertEqual(json.loads(n.line(task.stdout)), dict(applied=True, detail="accepted"))
                self.assertEqual(task.wait(timeout=2), 0)
        for args in [[], ["--cancel", "folder"], ["--cancel", "--timeout", "4"], ["folder", "--timeout", "0"]]:
            failed = self.process("warframe", "capture-rewards", *args)
            self.assertNotEqual(failed.wait(timeout=2), 0)
            self.assertNotIn(b"busy", failed.stderr.read())

    def test_no_wrong_type_or_missing_required_cell(self):
        listener = self.listen()
        for cell in ('text:"0"', '', 'flag:false'):
            task = self.process("--socket", self.peer, "--json", "warframe", "query", "inventory",
                                "--fields", "owned")
            with listener.accept()[0] as peer:
                peer.settimeout(3)
                self.assertIn("owned", remote(peer))
                respond(peer, 'id:1 dataset_page {cursor {epoch:1 revision:3} fields:"owned" total:1 '
                              'rows {values {' + cell + '}}}')
            out, err = task.communicate(timeout=3)
            self.assertNotEqual(task.returncode, 0)
            self.assertFalse(out)
            self.assertIn(b"cell type", err)

    def test_reject_changed_query_clock_on_continuation(self):
        listener = self.listen()
        task = self.process("--socket", self.peer, "--json", "warframe", "query", "fissures",
                            "expiry_ms>now", "--limit", "501", "--fields", "id")
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertNotIn("as_of_ms", remote(peer))
            start = 'dataset_page {cursor {epoch:1 revision:3} fields:"id" total:501 as_of_ms:'
            respond(peer, 'id:1 ' + start + '54 ' + 'rows {values {text:"x"}} ' * 500 + '}')
            self.assertIn("as_of_ms: 54", remote(peer))
            respond(peer, 'id:2 ' + start + '55 rows {values {text:"x"}}}')
        out, err = task.communicate(timeout=3)
        self.assertNotEqual(task.returncode, 0)
        self.assertFalse(out)
        self.assertIn(b"inconsistent", err)

    def test_watch_checks_source_editions_before_publishing_an_ordered_sample(self):
        listener = self.listen()

        def run(specs, attempts):
            task = self.process("--socket", self.peer, "--json", "warframe", "watch",
                                "--once", "--fields", "id", *specs)
            for replies in attempts:
                ticks = set()
                for source, projection in replies:
                    with listener.accept()[0] as peer:
                        peer.settimeout(3)
                        tick = re.search(r"as_of_ms: (\d+)", remote(peer))[1]
                        ticks.add(tick)
                        respond(peer, 'id:1 dataset_page { cursor {epoch:1 revision:%d} fields:"id" '
                                'world_revision:%d as_of_ms:%s total:1 rows {values {text:"v%d"}}}' %
                                (projection, source, tick, source))
                self.assertEqual(len(ticks), 1)
            out, err = task.communicate(timeout=3)
            self.assertEqual(err, b"")
            return task.returncode, json.loads(out)["specs"]

        # Different projections can legitimately share an edition. A rotation
        # mid-batch, however, must not publish even the first successful row.
        code, rows = run(["fissures", "world"], [[(4, 7), (5, 8)], [(6, 11), (6, 12)]])
        self.assertEqual(code, 0)
        self.assertEqual([row["added"] for row in rows], [["v6"], ["v6"]])
        self.assertTrue(all(row["initial"] for row in rows))
        # Two predicates over the same projection must share that revision too.
        # A separately sourced trader result may still be used.
        code, rows = run(["fissures", "fissures:id=x", "trader-items"],
                         [[(4, 7), (4, 8), (3, 9)], [(5, 8), (6, 9), (3, 9)]])
        self.assertEqual(code, 1)
        for row in rows[:2]:
            self.assertIn("source changed", row["error"])
            self.assertNotIn("rows", row)
        self.assertEqual(rows[2]["added"], ["v3"])

    def test_no_mixed_results(self):
        listener = self.listen()
        task = self.process("--socket", self.peer, "--json", "warframe", "query", "inventory",
                            "--limit", "501", "--fields", "item")
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertIn("limit: 500", remote(peer))
            rows = 'rows { values {text:"x"} } ' * 500
            respond(peer, 'id:1 dataset_page {cursor {epoch:1 revision:3} fields:"item" total:501 ' + rows + '}')
            continuation = remote(peer)
            for word in ("expected {", "epoch: 1", "revision: 3", "offset: 500", "limit: 1"):
                self.assertIn(word, continuation)
            respond(peer, 'id:2 dataset_page {cursor {epoch:1 revision:4} fields:"item" total:501 rows {values {text:"z"}}}')
        out, err = task.communicate(timeout=3)
        self.assertNotEqual(task.returncode, 0)
        self.assertFalse(out)
        self.assertIn(b"inconsistent", err)

    def send(self, method, params=None, ident=None):
        msg = dict(jsonrpc="2.0", method=method, params=params or {})
        if ident is not None:
            msg["id"] = ident
        self.server_rpc.stdin.write(json.dumps(msg).encode() + b"\n")

    def response(self, ident):
        reply = json.loads(n.line(self.server_rpc.stdout))
        self.assertEqual(reply["id"], ident)
        return reply

    def rpc(self, method, params=None):
        self.send(method, params, 99)
        return self.response(99)["result"]

    def start_mcp(self, *args, version="2025-11-25"):
        self.server_rpc = self.process("mcp", *args)
        self.assertIn("tools", self.rpc("initialize", dict(protocolVersion=version, capabilities={},
                                                           clientInfo=dict(name="test", version="1")))["capabilities"])
        self.send("notifications/initialized")

    def test_mcp_catalog_and_scope(self):
        self.start_mcp()
        tools = {r["name"] for r in self.rpc("tools/list")["tools"]}
        self.assertEqual(tools, {"query", "daemon_status", "forma_plan"})
        resources = [r["uri"] for r in self.rpc("resources/list")["resources"]]
        self.assertNotIn("retinue://warframe/schema/inventory", resources)
        self.assertNotIn("retinue://warframe/schema/player", resources)
        uri = "retinue://warframe/schema/relics"
        record = self.rpc("resources/read", dict(uri=uri))["contents"][0]
        self.assertEqual(json.loads(record["text"]), self.terminal("warframe", "datasets", "relics"))
        query = dict(name="query", arguments=dict(dataset="inventory", fields=["owned"]))
        self.assertTrue(self.rpc("tools/call", query)["isError"])
        status = self.rpc("tools/call", dict(name="daemon_status"))
        tool = json.loads(status["content"][0]["text"])
        resource = self.rpc("resources/read", dict(uri="retinue://daemon/status"))
        info = json.loads(resource["contents"][0]["text"])
        terminal = self.terminal("service", "status")
        self.assertLessEqual(tool.pop("uptime_ms"), info["uptime_ms"])
        self.assertLessEqual(info.pop("uptime_ms"), terminal.pop("uptime_ms"))
        self.assertEqual(tool, info)
        self.assertEqual(tool, terminal)
        self.assertEqual(tool["http"], {"queued": 0, "active": 0})
        self.assertEqual(tool["market"]["items"], 0)
        self.assertNotIn("age_ms", tool["market"])
        self.assertNotIn("observed_ms", tool["market"])
        self.assertNotIn("collectors", tools)
        self.send("tools/call", dict(name="overlay"), "bad")
        self.assertEqual(self.response("bad")["error"]["code"], -32602)
        owner = self.connect()
        attach(owner)
        observe(owner, 1, [("a", 123)])
        self.start_mcp("--player")
        output = self.rpc("tools/call", query)
        self.assertEqual(json.loads(output["content"][0]["text"])["rows"], [{"owned": 123}])
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:2 baseline:2 profile {name:"Test" level:7} equipment {item:"/suit"}
        }''', owner))
        params = dict(dataset="player", view="typed", filter="typed.player_level>=7",
                      fields=["type", "typed.player_level"])
        result = self.rpc("tools/call", dict(name="query", arguments=params))
        self.assertEqual(json.loads(result["content"][0]["text"])["rows"],
                         [{"type": "player_profile", "typed.player_level": 7}])
        params["offset"] = 1
        result = self.rpc("tools/call", dict(name="query", arguments=params))
        self.assertEqual(json.loads(result["content"][0]["text"])["rows"], [])

    def test_mcp_warframe_scope_and_negotiated_results(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("stock_receipt", observe(owner, 1, [("/gun", 3)]))
        query = dict(name="query", arguments=dict(dataset="inventory", fields=["owned"]))
        for version in ["2025-11-25", "2025-06-18", "2025-03-26"]:
            self.start_mcp("--warframe-player", version=version)
            tools = self.rpc("tools/list")["tools"]
            self.assertNotIn("poe2_session", {tool["name"] for tool in tools})
            self.send("tools/call", dict(name="poe2_session"), 1)
            self.assertEqual(self.response(1)["error"]["code"], -32602)
            result = self.rpc("tools/call", query)
            page = json.loads(result["content"][0]["text"])
            self.assertEqual(page["rows"], [{"owned": 3}])
            if version == "2025-03-26":
                self.assertNotIn("structuredContent", result)
            else:
                self.assertEqual(result["structuredContent"], page)
        self.start_mcp()
        denied = self.rpc("tools/call", query)
        self.assertTrue(denied["isError"])
        self.assertIn("error", denied["structuredContent"])
        self.assertEqual(denied["structuredContent"], json.loads(denied["content"][0]["text"]))
        meta = self.rpc("resources/list")["resources"]
        market = next(row for row in meta if row["uri"].endswith("/schema/market"))
        self.assertIn("cached quotes", market["description"])
        self.assertFalse(any(row["uri"].endswith("/schema/inventory") for row in meta))
        resource = self.rpc("resources/read", dict(uri=market["uri"]))
        self.assertEqual(json.loads(resource["contents"][0]["text"])["description"], market["description"])

    def test_mcp_resumes_a_bound_query_or_rejects_a_changed_source(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("stock_receipt", observe(owner, 1, [(str(i), i) for i in range(614)]))
        self.start_mcp("--warframe-player")

        def query(**args):
            reply = self.rpc("tools/call", dict(name="query", arguments=args))
            page = reply["structuredContent"]
            self.assertEqual(page, json.loads(reply["content"][0]["text"]))
            return page

        spec = dict(fields=["owned"], order="-owned", limit=500)
        first = query(dataset="inventory", **spec)
        end = query(cursor=first["next_cursor"])
        self.assertEqual(len(first["rows"]), 500)
        self.assertEqual([r["owned"] for r in first["rows"] + end["rows"]], list(reversed(range(614))))
        self.assertNotIn("next_cursor", end)
        for key in ("epoch", "revision", "as_of_ms"):
            self.assertEqual(first.get(key), end.get(key))
        self.assertNotIn("next_cursor", query(dataset="inventory", limit=0))
        group = query(datasets=["inventory"], offset=10, **spec)["results"][0]
        token = group["next_cursor"]
        self.assertEqual(query(cursor=token)["rows"][0], {"owned": 103})
        self.send("tools/call", dict(name="query", arguments=dict(cursor=token, dataset="player")), 1)
        self.assertEqual(self.response(1)["error"]["code"], -32602)
        self.assertIn("stock_receipt", observe(owner, 2, [("new", 9)]))
        self.assertIn("error", query(cursor=token))
        self.assertIn("error", query(cursor="unknown"))

    def test_mcp_snapshot_is_bound_read_only_at_launch(self):
        path = self.root / "world.json"
        path.write_text(json.dumps(dict(ActiveMissions=[], Sample=[dict(Price=3), dict(Price=7)])))
        stamp = int(time.time()) - 300
        os.utime(path, (stamp, stamp))
        self.start_mcp("--world-file", path, "--file-ttl", "60")
        spec = dict(dataset="world", filter="section=Sample", fields=["data.Price"], limit=1)
        page = self.rpc("tools/call", dict(name="query", arguments=spec))["structuredContent"]
        self.assertEqual(page["rows"], [{"data.Price": 3}])
        self.assertEqual(page["stale_observed_ms"], stamp * 1000)
        more = self.rpc("tools/call", dict(name="query", arguments=dict(cursor=page["next_cursor"])))
        self.assertEqual(more["structuredContent"]["rows"], [{"data.Price": 7}])
        self.assertEqual(more["structuredContent"]["as_of_ms"], page["as_of_ms"])
        self.assertEqual(path.stat().st_mtime, stamp)
        self.assertNotIn(str(path), json.dumps(page))
        self.assertFalse(self.rpc("tools/call", dict(name="daemon_status"))["isError"])

    def test_shared_loadout_not_a_path_or_arbitrary_request(self):
        sample = dict(capacity=5, slots=[dict(id="a", role="mod")],
                      members=[dict(id="first", mods=[dict(slot="a", drain=9, polarity="madurai")])])
        data = json.dumps(sample)
        source = self.root / "loadout.json"
        source.write_text(data)
        plan = self.terminal("warframe", "forma-plan", source)
        self.assertEqual(plan["status"], "optimal")
        self.assertEqual(plan["cost"], 1)
        self.assertEqual(plan["builds"][0]["used"], 5)
        output = subprocess.check_output([n.client, "--json", "warframe", "forma-plan", "-"],
                                         input=data.encode(), env=self.env, timeout=3)
        self.assertEqual(json.loads(output), plan)
        self.start_mcp()
        result = self.rpc("tools/call", dict(name="forma_plan", arguments=dict(loadout=sample)))
        self.assertEqual(json.loads(result["content"][0]["text"]), plan)
        for index, invalid in enumerate([dict(path=str(source)), dict(saved=dict(id="g", revision=3)),
                                         dict(loadout={**sample, "arbitrary": 1}), dict(loadout={"capacity": 2})]):
            self.send("tools/call", dict(name="forma_plan", arguments=invalid), index)
            self.assertEqual(self.response(index)["error"]["code"], -32602)
        for body in [b"{}", b"[", b" " * 65537, b'{"read_service":{}}']:
            failed = subprocess.run([n.client, "warframe", "forma-plan", "-"], env=self.env,
                                    input=body, capture_output=True, timeout=3)
            self.assertEqual(failed.returncode, 1)
            self.assertFalse(failed.stdout)

    def test_refresh_permission_and_source_bound_receipt(self):
        request = dict(name="update_knowledge", arguments=dict(source="world"))
        self.start_mcp("--player")
        self.send("tools/call", request, 1)
        self.assertEqual(self.response(1)["error"]["code"], -32602)
        listener = self.listen()
        self.start_mcp("--socket", self.peer, "--refresh")
        entries = self.rpc("tools/list")["tools"]
        tool = next(item for item in entries if item["name"] == "update_knowledge")
        self.assertFalse(tool["annotations"]["readOnlyHint"])
        self.assertEqual(tool["inputSchema"]["properties"]["source"]["enum"], REFRESH_SOURCES)
        for args in [dict(source="missing"), {}, dict(source="world", url="local")]:
            self.send("tools/call", dict(name="update_knowledge", arguments=args), 3)
            self.assertEqual(self.response(3)["error"]["code"], -32602)
        for source in ("WORLD", "COMMUNITY"):
            self.send("tools/call", request, 4)
            with listener.accept()[0] as peer:
                peer.settimeout(3)
                self.assertIn("KNOWLEDGE_WORLD", remote(peer))
                respond(peer, "id:1 knowledge_receipt { source:KNOWLEDGE_" + source + " }")
            reply = self.response(4)["result"]
            self.assertEqual(reply["isError"], source != "WORLD")
            if not reply["isError"]:
                self.assertEqual(json.loads(reply["content"][0]["text"]), dict(refreshed="world"))

    def test_mcp_cancellation_and_wrong_reply(self):
        listener = self.listen()
        self.start_mcp("--socket", self.peer)
        self.send("tools/call", dict(name="daemon_status"), "waiting")
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertIn("read_service", remote(peer))
            self.assertEqual(self.rpc("ping"), {})
            self.send("notifications/cancelled", dict(requestId="waiting"))
            self.assertEqual(peer.recv(1), b"")
        self.send("tools/call", dict(name="daemon_status"), 42)
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            remote(peer)
            respond(peer, "id:1 receipt {}")
        self.assertTrue(self.response(42)["result"]["isError"])

    def test_history_resolves_without_disappearing_or_reopening_in_doctor(self):
        owner = self.connect()
        attach(owner)
        def report(passed):
            check = f'name:"tooltip" {passed} detail:"missing price"'
            self.assertIn("receipt", self.query('report_health {build:"build1" checks {' + check + '}}', owner))

        report("passed:false")
        report("")
        self.assertEqual(self.terminal("warframe", "query", "incidents", "NOT resolved:true")["total"], 1)
        report("passed:true")
        self.assertFalse(self.terminal("warframe", "incidents")["issues"])
        self.stop()
        self.start()
        archived = self.terminal("warframe", "query", "incidents", "resolved:true AND detail~price")["rows"]
        self.assertEqual(len(archived), 1)
        self.assertEqual(archived[0]["application"], "companion")
        self.assertGreaterEqual(archived[0]["resolved_ms"], archived[0]["last_ms"])
        self.assertFalse(self.terminal("warframe", "incidents")["issues"])
        owner = self.connect()
        attach(owner)
        report("passed:false")
        self.assertEqual(self.terminal("warframe", "query", "incidents", "name=tooltip")["total"], 2)
        self.assertEqual(len(self.terminal("warframe", "incidents")["issues"]), 1)

    def test_history_keeps_reason_changes_with_their_episode(self):
        owner = self.connect()
        attach(owner, game="POE2")
        def report(build, detail, passed="false"):
            check = f'name:"reader" passed:{passed} detail:"{detail}"'
            self.assertIn("receipt", self.query(f'report_health {{build:"{build}" checks {{{check}}}}}', owner))

        report("v1", "first")
        report("v1", "first")
        report("v2", "first")
        report("v2", "second")
        report("v2", "", "true")
        report("v2", "reopened")
        self.assertEqual(self.terminal("warframe", "incidents", "--history")["issues"], [])
        self.assertEqual(self.terminal("poe2", "incidents", "--check", "other")["issues"], [])
        self.stop()
        self.start()
        args = ["poe2", "incidents", "--history", "--check", "reader"]
        rows = self.terminal(*args)["issues"]
        self.assertEqual(len(rows), 2)
        old = next(r for r in rows if r["resolved"])
        new = next(r for r in rows if not r["resolved"])
        self.assertEqual((new["detail"], new["previous"], new["count"]), ("reopened", [], 1))
        self.assertEqual((old["detail"], old["application"], old["count"]), ("second", "companion", 3))
        self.assertGreaterEqual(old["resolved_at"], old["last"])
        self.assertEqual([(p["report"], p["build"], p["detail"]) for p in old["previous"]],
                         [(1, "v1", "first"), (2, "v2", "first")])
        text = subprocess.check_output([n.client, *args], env=self.env, text=True, timeout=5)
        for marker in ("[resolved] reader", "[open] reader", "Report 1", "Resolved:"):
            self.assertIn(marker, text)
        [now] = self.terminal("poe2", "incidents")["issues"]
        self.assertEqual(now["detail"], "reopened")
        self.assertNotIn("previous", now)

    def test_previous_schema_and_change_retention(self):
        owner = self.connect()
        attach(owner, game="POE2")
        def report(ok):
            self.assertIn("receipt", self.query('report_health {build:"v9" checks {name:"reader" passed:'
                                                + ok + ' detail:"legacy"}}', owner))
        report("false")
        report("true")
        report("false")
        self.stop()
        with sqlite3.connect(self.db) as db:
            db.executescript("""
                DROP TRIGGER incident_changed;
                DROP TRIGGER incident_closed;
                DROP TRIGGER incident_retired;
                DROP TABLE incident_change;
                PRAGMA user_version=9;
            """)
        self.start()
        args = ("poe2", "incidents", "--history")
        before = self.terminal(*args)["issues"]
        self.assertEqual(sorted(r["resolved"] for r in before), [False, True])
        self.assertTrue(all(r["detail"] == "legacy" and not r["previous"] for r in before))
        self.stop()
        with sqlite3.connect(self.db) as db:
            db.executemany("UPDATE incidents SET detail=?, count=count+1 WHERE name='reader'",
                           [(str(i),) for i in range(515)])
        self.start()
        after = self.terminal(*args)["issues"]
        [active] = [r for r in after if not r["resolved"]]
        self.assertEqual(active["count"], 516)
        self.assertEqual(active["detail"], "514")
        self.assertEqual([p["report"] for p in active["previous"]], list(range(4, 516)))
        self.assertEqual(next(r for r in after if r["resolved"])["previous"], [])
        self.assertEqual(self.terminal("poe2", "incidents")["issues"][0]["count"], 516)

    def test_upgrading_open_incidents_preserves_them_and_bounds_only_the_archive(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("receipt", self.query('report_health {build:"v4" checks {name:"old" passed:false} '
                                            'checks {name:"open" passed:false}}', owner))
        self.stop()
        with sqlite3.connect(self.db) as db:
            db.executescript("DROP TABLE resolution_audit; DROP TABLE resolution_issue; DROP TABLE resolved_incident; DROP TABLE capture_observation; PRAGMA user_version=4;")
            game = db.execute("SELECT game FROM incidents LIMIT 1").fetchone()[0]
        self.start()
        self.assertEqual(self.terminal("warframe", "query", "incidents")["total"], 2)
        self.stop()
        with sqlite3.connect(self.db) as db:
            db.executemany("INSERT INTO resolved_incident VALUES(NULL,?,?, 'v4','',1,1,1,1)",
                           [(game, str(i)) for i in range(1024)])
        self.start()
        owner = self.connect()
        attach(owner)
        self.assertIn("receipt", self.query('report_health {build:"v5" checks {name:"old" passed:true}}', owner))
        self.assertEqual(self.terminal("warframe", "query", "incidents", "resolved:true")["total"], 1024)
        self.assertEqual(self.terminal("warframe", "query", "incidents", "name=old")["rows"][0]["build"], "v4")
        self.assertEqual(self.terminal("warframe", "incidents")["issues"][0]["name"], "open")

    def test_captures_separate_current_request_last_result_and_public_metadata(self):
        owner = self.connect()
        attach(owner)
        pipeline = dict(read_errors=3, last_read_error="unavailable response bytes")
        report = json.dumps(json.dumps(dict(game=dict(pid=os.getpid()), collector=dict(
            inventory_active=True, last_observed_at=500, inventory_pipeline=pipeline))))
        def capture(payload):
            self.assertIn("receipt", self.query(
                'report_health {build:"b" player_sources:' + report + ' capture {' + payload + '}}', owner))

        capture('job:"a" state:"saved" directory:"/previous" elapsed_ms:120 read_bytes:200 written_bytes:80')
        capture('job:"b" state:"armed" directory:"/next"')
        live = self.terminal("warframe", "query", "captures", "current:true", "--order", "source")["rows"]
        self.assertEqual([(r["source"], r["job"]) for r in live], [("capture", "b"), ("collector", None)])
        collector = self.terminal("warframe", "query", "captures", "data.inventory_active=true",
                                  "--fields", "source,updated_ms,data.inventory_active")["rows"]
        self.assertEqual(collector, [{"source": "collector", "updated_ms": 500, "data.inventory_active": True}])
        fields = ["current", "data.inventory_pipeline.read_errors", "data.inventory_pipeline.last_read_error"]
        def diagnostics(current):
            rows = self.terminal("warframe", "query", "captures", "source:collector", "--fields", ",".join(fields))["rows"]
            self.assertEqual(rows, [dict(zip(fields, (current, 3, "unavailable response bytes")))])

        diagnostics(True)
        # Offline collector reports belong to the saved inventory, not to a stand-alone health journal.
        self.assertIn("published: true", self.query('''observe_stock {
            sequence:1 baseline:1 profile {name:"Test" level:7} equipment {item:"/suit"}
        }''', owner))
        key = "a" * 64
        self.assertIn("receipt", self.query(f'observe_rotation {{build:"{key}" seed:9 pools {{build:"{key}" '
                                           'suits:"s" primaries:"p" secondaries:"x" melees:"m" }}', owner))
        self.stop()
        self.start()
        rows = self.terminal("warframe", "query", "captures")["rows"]
        self.assertFalse(any(row["current"] for row in rows))
        saved = {row["source"]: row for row in rows}
        self.assertEqual(saved["capture"]["job"], "b")
        self.assertEqual(saved["capture_result"]["job"], "a")
        self.assertEqual(saved["capture_result"]["written_bytes"], 80)
        diagnostics(False)
        self.assertEqual(saved["game_metadata"]["data"]["pools"]["suits"], 1)
        self.assertEqual(saved["game_metadata"]["data"]["executable_sha256"], key)
        self.assertNotIn("seed", json.dumps(saved))

    def test_grouped_terminal_and_mcp_keep_pages_and_errors_separate(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("stock_receipt", observe(owner, 1, [(str(i), i) for i in range(614)]))
        order = ["equipment", "inventory", "incidents", "captures", "inventory"]
        group = self.terminal("warframe", "query", ",".join(order), "--limit", "600")["results"]
        self.assertEqual([row["dataset"] for row in group], order[:-1])
        self.assertIn("error", group[0])
        self.assertEqual(len(group[1]["rows"]), 600)
        self.assertEqual(group[1]["total"], 614)
        self.assertEqual(group[2]["total"], 0)
        self.assertEqual(group[3]["rows"][0]["source"], "game_metadata")
        self.start_mcp("--player")
        query = dict(name="query", arguments=dict(datasets=order, filter="owned>610", limit=2, order="-owned"))
        result = self.rpc("tools/call", query)
        self.assertFalse(result.get("isError"))
        pages = json.loads(result["content"][0]["text"])["results"]
        self.assertEqual([row["owned"] for row in pages[1]["rows"]], [613, 612])
        self.assertIn("error", pages[-1])
        self.send("tools/call", dict(name="query", arguments=dict(dataset="inventory", datasets=order)), 5)
        self.assertEqual(self.response(5)["error"]["code"], -32602)

    def test_no_private_fanout_and_cancel_entire_public_group(self):
        listener = self.listen()
        self.start_mcp("--socket", self.peer)
        for name in ("player", "incidents", "captures", "logs", "diagnostics", "all"):
            result = self.rpc("tools/call", dict(name="query", arguments=dict(datasets=["items", name])))
            self.assertTrue(result["isError"])
        listener.setblocking(False)
        with self.assertRaises(BlockingIOError):
            listener.accept()
        listener.settimeout(3)
        self.send("tools/call", dict(name="query", arguments=dict(datasets=["items", "mods"])), "group")
        with listener.accept()[0] as a, listener.accept()[0] as b:
            for peer in (a, b):
                peer.settimeout(3)
                self.assertIn("read_dataset", remote(peer))
            self.assertEqual(self.rpc("ping"), {})
            self.send("notifications/cancelled", dict(requestId="group"))
            self.assertEqual((a.recv(1), b.recv(1)), (b"", b""))

    def test_discovery_matches_search_scope_and_keeps_private_names_opt_in(self):
        catalog = self.terminal("warframe", "datasets")
        self.assertEqual(catalog["default"], ["world", "mods", "items", "codex", "enemies", "drops"])
        self.assertEqual(catalog["all"], catalog["default"] + [
            "player", "market", "diagnostics", "incidents", "captures", "logs"])
        def discover():
            result = self.rpc("resources/read", dict(uri="retinue://warframe/datasets"))
            return json.loads(result["contents"][0]["text"])

        self.start_mcp()
        public = discover()
        self.assertEqual(public["default"], catalog["default"])
        self.assertNotIn("all", public)
        self.assertFalse(any(row["personal"] for row in public["datasets"]))
        self.start_mcp("--player")
        self.assertEqual(discover(), catalog)


    def test_archimedea_equipment_is_never_part_of_public_world_access(self):
        self.start_mcp()
        resources = [r["uri"] for r in self.rpc("resources/list")["resources"]]
        self.assertIn("retinue://warframe/schema/archimedea", resources)
        for name in ("archimedea-loadouts", "archimedea-personal"):
            self.assertNotIn("retinue://warframe/schema/" + name, resources)
            request = dict(name="query", arguments=dict(dataset=name))
            self.assertTrue(self.rpc("tools/call", request)["isError"])
        self.start_mcp("--player")
        resources = [r["uri"] for r in self.rpc("resources/list")["resources"]]
        for name in ("archimedea-loadouts", "archimedea-personal"):
            self.assertIn("retinue://warframe/schema/" + name, resources)

    def test_world_provenance_reaches_mcp_and_cannot_change_during_paging(self):
        listener = self.listen()
        self.start_mcp("--socket", self.peer)
        request = dict(name="query", arguments=dict(dataset="fissures", fields=["id"]))
        self.send("tools/call", request, 42)
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertIn("fissures", remote(peer))
            respond(peer, 'id:1 dataset_page {cursor {epoch:1 revision:3} fields:"id" total:1 '
                          'stale_observed_ms:1234 rows {values {text:"one"}}}')
        result = self.response(42)["result"]
        self.assertEqual(json.loads(result["content"][0]["text"])["stale_observed_ms"], 1234)
        task = self.process("--socket", self.peer, "--json", "warframe", "query", "fissures",
                            "--limit", "501", "--fields", "id")
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertIn("fissures", remote(peer))
            page = 'dataset_page {cursor {epoch:1 revision:3} fields:"id" total:501 '
            respond(peer, "id:1 " + page + 'rows {values {text:"one"}} ' * 500 + "}")
            self.assertIn("offset: 500", remote(peer))
            respond(peer, "id:2 " + page + 'stale_observed_ms:1234 rows {values {text:"two"}}}')
        out, err = task.communicate(timeout=4)
        self.assertNotEqual(task.returncode, 0)
        self.assertFalse(out)
        self.assertIn(b"inconsistent", err)


    def test_world_schema_discovers_typed_views_and_actual_default_projection(self):
        self.start_mcp()
        uri = "retinue://warframe/datasets"
        catalog = json.loads(self.rpc("resources/read", dict(uri=uri))["contents"][0]["text"])
        views = {d["name"]: d for d in catalog["datasets"] if d.get("source") == "world"}
        self.assertIn("world", views)
        self.assertNotIn("archimedea-loadouts", views)
        self.assertNotIn("archimedea-personal", views)
        self.assertEqual(views["baro"]["section"], views["baro-items"]["section"])
        self.assertEqual(views["alerts"]["section"], "Alerts")
        schema = json.loads(self.rpc("resources/read", dict(uri="retinue://warframe/schema/alerts"))[
            "contents"][0]["text"])
        self.assertEqual(schema, views["alerts"])
        self.assertEqual(schema, self.terminal("warframe", "datasets", "alerts"))
        defaults = [field["name"] for field in schema["fields"] if field["default"]]
        self.assertIn("name", defaults)
        self.assertNotIn("data", defaults)
        listener = self.listen()
        task = self.process("--socket", self.peer, "--json", "warframe", "query", "alerts")
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertEqual(re.findall(r'fields: "([^"]+)"', remote(peer)), defaults)
            respond(peer, 'id:1 dataset_page {cursor {epoch:1 revision:3} ' +
                    ' '.join(f'fields:"{k}"' for k in defaults) + '}')
        self.assertEqual(task.wait(timeout=4), 0)


    def test_log_sources_rotation_privacy_and_mcp(self):
        def logs(*args):
            return self.terminal("warframe", "query", "logs", *args)["rows"]

        self.assertEqual(logs(), [])
        folder = self.root / "games/warframe"
        folder.mkdir(parents=True, exist_ok=True)
        active = folder / "companion.log"
        (folder / "companion.log.1").write_text("old line with no clock\n")
        entry = dict(timestamp_ms=1234, event="metadata.failed", level="warn",
                     message="adapter unavailable", pid=21, extra=dict(report=53, token="private-value"))
        active.write_text(json.dumps(entry) + '\n{"event":"unfinished')
        (self.root / "daemon.log.1").write_text("2026-01-02T01:02:03Z warning: oldest warning\n")
        (self.root / "daemon.log.0").write_text("token=private-value\n")
        (self.root / "daemon.log").write_text(json.dumps(
            dict(timestamp_ms=2300, level="warn", event="service.a", message="lookup failed")) + "\n")
        self.stop()
        self.start()
        rows = logs("--fields", "application,timestamp_ms,message,event,path,level,id,data")
        self.assertEqual(len(rows), 5)
        self.assertNotIn("private-value", json.dumps(rows))
        self.assertEqual([r["message"] for r in rows[:3]],
                         ["oldest warning", "lookup failed", "adapter unavailable"])
        self.assertEqual(rows[2]["path"], str(active))
        self.assertEqual(rows[2]["id"], f"{active}:1")
        self.assertEqual(rows[2]["data"]["extra"], {"report": 53})
        self.assertEqual(logs("application=companion timestamp_ms=null")[0]["message"], "old line with no clock")
        self.assertEqual(len(logs("timestamp_ms>2000 level=warn message~failed")), 1)
        self.assertEqual(len(logs("data.pid=021")), 1)
        self.assertFalse(self.terminal("warframe", "incidents")["issues"])
        self.start_mcp("--player")
        answer = self.rpc("tools/call", dict(name="query", arguments=dict(
            dataset="logs", filter="event=metadata.failed data.pid=21", fields=["id", "data.extra.report"])))
        self.assertEqual(json.loads(answer["content"][0]["text"])["rows"],
                         [{"id": f"{active}:1", "data.extra.report": 53}])

    def test_log_snapshot_rejects_mixed_pages_and_unsafe_files(self):
        path = self.root / "daemon.log"
        path.write_text("truncated-" + "a" * (1 << 20) + "\nkept\nlast\n")
        page = self.query('read_dataset {dataset:"logs" limit:1 fields:"message"}')
        self.assertIn("total: 2", page)
        self.assertIn('text: "kept"', page)
        mark = re.search(r"cursor \{([^}]+)\}", page)[1]
        with path.open("a") as out:
            out.write("next\n")
        self.assertIn("CONFLICT", self.query(
            f'read_dataset {{dataset:"logs" fields:"message" offset:1 expected {{{mark}}} }}'))
        path.unlink()
        path.symlink_to(self.db)
        self.assertIn("STORAGE", self.query('read_dataset {dataset:"logs"}'))
        path.unlink()
        os.mkfifo(path)
        self.assertIn("STORAGE", self.query('read_dataset {dataset:"logs"}'))
        path.unlink()
        self.assertEqual(self.terminal("warframe", "query", "logs")["total"], 0)

    def test_unreadable_log_entry_is_redacted_in_isolation(self):
        (self.root / "daemon.log").write_text(
            '{"event":"first"}\n{broken\n  {"token":"private-value",\n{"event":"last"}\n')
        rows = self.terminal("warframe", "query", "logs", "--fields", "event,message,data")["rows"]
        self.assertEqual([r["event"] for r in rows], ["first", "log.unreadable", "log.unreadable", "last"])
        self.assertNotIn("private-value", json.dumps(rows))
        self.start_mcp("--player")
        call = self.rpc("tools/call", dict(name="query", arguments=dict(
            dataset="logs", fields=["event", "message", "data"])))
        self.assertEqual(json.loads(call["content"][0]["text"])["rows"], rows)

    def test_unsafe_journal_preserves_other_sources(self):
        folder = self.root / "games/warframe"
        folder.mkdir(parents=True, exist_ok=True)
        active = folder / "companion.log"
        unrelated = self.root / "unrelated"
        unrelated.write_text("private-value\n")
        active.symlink_to(unrelated)
        archive = folder / "companion.log.1"
        archive.write_text("retained event\n")
        daemon = self.root / "daemon.log"
        daemon.write_text("service event\n")

        def logs():
            return self.terminal("warframe", "query", "logs", "--fields", "application,path,event,message")["rows"]

        rows = logs()
        self.assertEqual(len(rows), 3)
        self.assertNotIn("private-value", json.dumps(rows))
        self.assertEqual([(r["application"], r["path"]) for r in rows if r.get("event") == "log.unavailable"],
                         [("companion", str(active))])
        self.assertIn("service event", [r["message"] for r in rows])
        self.assertIn("retained event", [r["message"] for r in rows])
        active.unlink()
        active.write_text("live event\n")
        daemon.unlink()
        os.mkfifo(daemon)
        rows = logs()
        self.assertIn("live event", [r["message"] for r in rows])
        self.assertEqual([r["application"] for r in rows if r.get("event") == "log.unavailable"], ["daemon"])

    def test_query_zero_limit_counts_without_fetching_rows(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("stock_receipt", observe(owner, 1, [("a", 1), ("b", 2), ("c", 3)]))
        def count(page):
            self.assertEqual(page["total"], 2)
            self.assertEqual(page["rows"], [])
        count(self.terminal("warframe", "query", "inventory", "owned>1", "--limit", "0",
                            "--offset", "1", "--order", "owned"))
        self.start_mcp("--player")
        call = self.rpc("tools/call", dict(name="query", arguments=dict(
            dataset="inventory", filter="owned>1", limit=0)))
        count(json.loads(call["content"][0]["text"]))
        # Omitted and explicit zero remain distinguishable on the wire.
        query = 'read_dataset { dataset:"inventory" fields:"owned" %s }'
        self.assertIn("rows {", self.query(query % ""))
        reply = self.query(query % "limit:0")
        self.assertNotIn("rows {", reply)
        self.assertIn("total: 3", reply)

    def test_abandoned_capture_expiry_and_cached_equipment_failure(self):
        owner = self.connect()
        attach(owner)
        key = "a" * 64
        self.assertIn("receipt", self.query(f'observe_rotation {{build:"{key}" seed:11 pools {{build:"{key}" '
                                           'suits:"s" primaries:"p" secondaries:"x" melees:"m" }}', owner))
        cache = self.root / "warframe/equipment.pb"
        os.utime(cache, ns=(1234000000, 1234000000))
        def report(pid, running, outcome):
            source = json.dumps(json.dumps(dict(game=dict(pid=pid, running=running),
                                                collector=dict(last_observed_at=80))))
            self.assertIn("receipt", self.query('report_health {build:"a" player_sources:' + source +
                ' checks {name:"equipment_pools" passed:false detail:"reader unavailable"} capture {' +
                outcome + '}}', owner))

        def rows():
            return {row["source"]: row for row in self.terminal("warframe", "query", "captures")["rows"]}

        report(os.getpid(), True, 'job:"previous" state:"saved" expires_ms:100 written_bytes:40')
        self.assertTrue(rows()["collector"]["current"])
        report(os.getpid() + 1, True, 'job:"b" state:"armed" expires_ms:200')
        self.assertFalse(rows()["collector"]["current"])
        report(os.getpid(), False, 'job:"b" state:"armed" expires_ms:200')
        live = rows()
        self.assertFalse(live["collector"]["current"])
        self.assertEqual(live["capture"]["state"], "armed")
        self.assertEqual(self.terminal("warframe", "status")["capture"]["expires_ms"], 200)
        self.stop()
        self.start()
        saved = rows()
        self.assertFalse(any(row["current"] for row in saved.values()))
        self.assertEqual(saved["capture"]["state"], "expired")
        self.assertEqual(saved["capture_result"]["job"], "previous")
        self.assertEqual(saved["capture_result"]["expires_ms"], 100)
        pool = saved["game_metadata"]
        self.assertEqual(pool["state"], "cached")
        self.assertEqual(pool["updated_ms"], 1234)
        self.assertGreater(pool["revision"], 0)
        self.assertEqual(pool, live["game_metadata"])
        self.assertEqual(pool["error"], "reader unavailable")
        self.assertNotIn("seed", json.dumps(pool))
        self.start_mcp("--player")
        answer = self.rpc("tools/call", dict(name="query", arguments=dict(
            dataset="captures", filter="expires_ms<now state=expired", fields=["job", "current"])))
        self.assertEqual(json.loads(answer["content"][0]["text"])["rows"], [{"job": "b", "current": False}])
        owner = self.connect()
        attach(owner)
        self.assertIn("receipt", self.query(
            'report_health {build:"b" checks {name:"equipment_pools" passed:true}}', owner))
        recovered = rows()
        self.assertFalse(recovered["capture"]["current"])
        self.assertIsNone(recovered["game_metadata"]["error"])
        self.assertEqual(recovered["game_metadata"]["revision"], pool["revision"])
        cache.write_bytes(b"invalid")
        self.assertEqual(rows()["game_metadata"]["state"], "unreadable")
        cache.unlink()
        self.assertEqual(rows()["game_metadata"]["state"], "empty")

    def test_version_six_probes_do_not_invent_capture_expiry(self):
        owner = self.connect()
        attach(owner)
        self.assertIn("receipt", self.query('report_health {build:"b" capture {job:"existing" state:"armed"}}', owner))
        self.stop()
        with sqlite3.connect(self.db) as db:
            db.executescript("ALTER TABLE capture_observation DROP COLUMN expires_ms; PRAGMA user_version=6;")
            subprocess.run([n.daemon, "--check", self.root], check=True, capture_output=True, timeout=3)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (6,))
        self.start()
        row = self.terminal("warframe", "query", "captures", "source=capture")["rows"][0]
        self.assertEqual((row["job"], row["state"], row["expires_ms"], row["current"]),
                         ("existing", "armed", None, False))

    def test_cli_and_mcp_unicode_query_predicates(self):
        folder = self.root / "official"
        folder.mkdir()
        summer = "\u00c9t\u00e9"
        # The Kelvin sign lowers to one ASCII byte; the Deseret letter uses four bytes.
        other = "\u212a\U00010400"
        mods = [dict(uniqueName="/a", name=summer), dict(uniqueName="/b", name=other)]
        (folder / "ExportUpgrades_en.json").write_text(json.dumps(dict(ExportUpgrades=mods)))
        self.start_mcp("--exports-dir", str(folder))
        for expr, name in (("\u00e9t\u00e9", summer), ("name=\u00e9t\u00e9", summer),
                           ("name~\u00e9T", summer), ("name!=\u00e9t\u00e9", other), ("name:\u00e9T", summer),
                           ("name=k\U00010428", other)):
            with self.subTest(expr=expr):
                page = self.terminal("warframe", "query", "mods", expr, "--exports-dir", str(folder),
                                     "--fields", "name")
                self.assertEqual(page["rows"], [dict(name=name)])
                params = dict(dataset="mods", filter=expr, fields=["name"])
                result = self.rpc("tools/call", dict(name="query", arguments=params))
                self.assertFalse(result.get("isError"))
                self.assertEqual(json.loads(result["content"][0]["text"])["rows"], page["rows"])

    def test_mcp_uses_only_local_directories_bound_at_launch(self):
        folder = self.root / "official"
        folder.mkdir()
        (folder / "ExportUpgrades_en.json").write_text(json.dumps(dict(
            ExportUpgrades=[dict(uniqueName="/A", name="Local", baseDrain=2)])))
        self.start_mcp("--exports-dir", str(folder))
        for subject in (dict(dataset="mods"), dict(datasets=["mods"])):
            request = dict(name="query", arguments=dict(**subject, fields=["name"]))
            result = self.rpc("tools/call", request)
            self.assertFalse(result.get("isError"))
            body = json.loads(result["content"][0]["text"])
            table = body if "dataset" in subject else body["results"][0]
            self.assertEqual(table["rows"], [{"name": "Local"}])
        for key in ("exports_dir", "knowledge_dir", "directory"):
            self.send("tools/call", dict(name="query", arguments={"dataset": "mods", key: str(folder)}), 5)
            self.assertEqual(self.response(5)["error"]["code"], -32602)



    def test_mcp_refresh_permission_cannot_select_a_file_or_export_a_document(self):
        self.start_mcp("--refresh", "--player")
        output = self.root / "state.json"
        for key in ("world_file", "trader_file", "snapshot", "file_ttl", "path"):
            for tool, spec in [("query", dict(dataset="world")), ("update_knowledge", dict(source="world"))]:
                self.send("tools/call", dict(name=tool, arguments={**spec, key: str(output)}), 2)
                self.assertEqual(self.response(2)["error"]["code"], -32602, (key, tool))
        self.assertFalse(output.exists())


    def test_visibility_command_requests_grace_before_dispatch_only(self):
        listener = self.listen()
        for game, control, direction in [("warframe", "overlay", "hide"), ("poe2", "hud", "show")]:
            task = self.process("--socket", self.peer, "--json", game, control, direction)
            with listener.accept()[0] as peer:
                peer.settimeout(3)
                request = remote(peer)
                self.assertIn("wait_for_reader: true", request)
                self.assertIn(f"action: {control.upper()}_{direction.upper()}", request)
                respond(peer, "id:1 command_result {ticket:9 applied:true}")
            self.assertTrue(json.loads(n.line(task.stdout))["applied"])
            self.assertEqual(task.wait(timeout=2), 0)

    def test_mcp_announcement_language_reaches_only_announcement_queries(self):
        listener = self.listen()
        self.start_mcp("--socket", self.peer)
        args = dict(dataset="announcements", fields=["name"], language="fr")
        self.send("tools/call", dict(name="query", arguments=args), 42)
        with listener.accept()[0] as peer:
            peer.settimeout(3)
            self.assertIn('language: "fr"', remote(peer))
            respond(peer, 'id:1 dataset_page {cursor {epoch:1 revision:3} fields:"name" total:1 '
                          'rows {values {text:"Bonjour"}}}')
        self.assertIn("Bonjour", self.response(42)["result"]["content"][0]["text"])
        args["dataset"] = "fissures"
        self.assertTrue(self.rpc("tools/call", dict(name="query", arguments=args))["isError"])
        listener.setblocking(False)
        with self.assertRaises(BlockingIOError):
            listener.accept()


    def test_poe_session_is_a_scoped_snapshot_with_changes_not_live_authority(self):
        from exile import sample, publish, watch_request

        op = dict(name="poe2_session")
        self.start_mcp("--refresh")
        self.assertNotIn(op["name"], {t["name"] for t in self.rpc("tools/list")["tools"]})
        self.send("tools/call", op, "denied")
        self.assertEqual(self.response("denied")["error"]["code"], -32602)

        self.start_mcp("--player")
        self.assertIn(op["name"], {t["name"] for t in self.rpc("tools/list")["tools"]})
        self.send("tools/call", dict(op, arguments=dict(watch=True)), "bad")
        self.assertEqual(self.response("bad")["error"]["code"], -32602)

        def check(live):
            reply = self.rpc("tools/call", op)
            self.assertFalse(reply.get("isError"), reply)
            data = json.loads(reply["content"][0]["text"])
            self.assertEqual(data.pop("events"), self.terminal("poe2", "events")["events"])
            self.assertEqual(data, self.terminal("poe2", "session"))
            self.assertEqual(data["connected"], live)
            self.assertEqual(data["historical"], not live)
            if not live:
                self.assertNotIn("progress", data)
                self.assertNotIn("identity", data)
            return data

        with self.connect() as game:
            self.assertIn("POE2", attach(game, game="POE2"))
            for seq in (1, 2):
                self.assertIn("receipt {", publish(game, sample(seq, gold=20*seq)))
            live = check(True)
            self.assertEqual(live["sequence"], 2)
            events = self.terminal("poe2", "events")["events"]
            self.assertTrue(any(e["kind"] == "gold" and e["sequence"] == 2 for e in events))
            with self.connect() as peer:
                peer.sendall(watch_request())
                cursor = n.receive(peer)
                peer.sendall(watch_request(cursor))
                game.close()
                self.assertIn("gap: true", n.receive(peer))
        saved = check(False)
        self.assertEqual(saved["snapshot"], live["snapshot"])
        self.stop()
        self.start()
        self.assertEqual(check(False), saved)
        self.assertEqual(self.terminal("poe2", "events")["events"], events)

    def test_player_document_discovery_respects_scope_and_sanitization(self):
        from player import payload

        owner = self.connect()
        attach(owner)
        http = payload({"raw": {"NewStuff": [{"Future": [{"Count": 706321, "Seen": True,
                                                          "token": "private-marker"}]}]}})
        self.assertIn("published: true", self.query(f'''observe_stock {{
            sequence:1 baseline:1 inventory_source:"{http}"
        }}''', owner))
        owner.close()
        self.stop()
        self.start()

        def find(term):
            params = dict(dataset="player", view="raw", filter=f"collection=NewStuff {term}",
                          fields=["type", "data.Future"])
            return self.rpc("tools/call", dict(name="query", arguments=params))

        self.start_mcp()
        self.assertTrue(find("Future")["isError"])
        self.start_mcp("--player")
        for term in ("Future", "706321", "true"):
            with self.subTest(term=term):
                rows = json.loads(find(term)["content"][0]["text"])["rows"]
                self.assertEqual(rows, [{"type": "player_raw", "data.Future": [{"Count": 706321, "Seen": True}]}])
        for term in ("token", "private-marker"):
            with self.subTest(term=term):
                self.assertEqual(json.loads(find(term)["content"][0]["text"])["rows"], [])


REFRESH_SOURCES = ["exports", "community", "world", "nodes", "languages", "star-chart", "trader", "manifest",
                   "recipes", "weapons", "warframes", "resources", "upgrades", "wfcd"]


if __name__ == "__main__":
    unittest.main(argv=[__file__])
