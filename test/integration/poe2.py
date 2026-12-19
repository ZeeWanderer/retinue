#!/usr/bin/env python3
"""Staged PoE2 native session API/CLI smoke test using synthetic wire samples.

Run: make test-poe2, or rerun this script with --stage after building fixture-codec.
No games, memory reads, builds, or live daemon access. Native reader/transport tests
run separately. Reports stay under research/retinue/tests/poe2 unless --output
is supplied. Temporary runtime files are removed; all owned processes are stopped.
"""

import argparse
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

REPOSITORY = Path(__file__).resolve().parents[2]


def sample(sequence, status="observed"):
    process = {"pid": 42, "started": 1000, "executable": "/fixture/PathOfExile_x64.exe",
               "image_base": 0x140000000}
    snapshot = {
        "scene": "in_game", "states": ["InGameState"],
        "player": {"name": "ExampleCharacter", "class": "Huntress", "level": 2,
                   "experience": 600, "gold": 42, "life": 100},
        "area": {"name": "The Riverbank", "in_town": False, "change_key": 7},
        "panels": {"inventory": False, "stash": None}, "issues": [],
        "social": {"local": {"character": "ExampleCharacter", "account": "Example#1234",
                              "league": "Standard"}, "party": []},
        "entities": {"tree": 0x100000, "area_key": 7, "count": 2,
                     "unique_monsters": [{"id": 3, "address": 0x110000,
                                          "name": "Example Unique", "life": 100}]},
    }
    return {"stream": "native-fixture", "sequence": sequence,
            "observed_at": 1791678000000 + sequence * 30000, "status": status,
            "process": None if status == "waiting" else process,
            "snapshot": snapshot if status == "observed" else None,
            "error": "layout unresolved" if status == "error" else None}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def only(paths, description):
    paths = list(paths)
    require(len(paths) == 1, f"expected exactly one {description}: {paths}")
    return paths[0]


def await_ready(predicate, process, description, timeout=8):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        require(process.poll() is None, f"{description} exited: {process.returncode}")
        if predicate():
            return
        time.sleep(0.05)
    raise TimeoutError(f"waiting for {description}")


class Codec:
    def __init__(self, process):
        self.process = process

    def convert(self, **value):
        self.process.stdin.write(json.dumps(value).encode() + b"\n")
        self.process.stdin.flush()
        result = json.loads(self.process.stdout.readline())
        require("error" not in result, f"native fixture codec: {result.get('error')}")
        return result


class Peer:
    def __init__(self, path, evidence, codec):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(8)
        self.sock.connect(str(path))
        self.buffer = b""
        self.evidence = evidence
        self.codec = codec
        self.native = False

    def send(self, value):
        payload = (bytes(self.codec.convert(encode=value, game="poe2")["bytes"])
                   if self.native else json.dumps(value).encode() + b"\n")
        self.sock.sendall(payload)

    def receive(self):
        def complete():
            if not self.native:
                return b"\n" in self.buffer
            if len(self.buffer) < 4:
                return False
            length = int.from_bytes(self.buffer[:4], "big")
            require(0 < length <= 1024 * 1024, "API frame exceeded fixture limit")
            return len(self.buffer) >= length + 4

        while not complete():
            chunk = self.sock.recv(8192)
            require(chunk, "API disconnected before expected frame")
            self.buffer += chunk
            require(len(self.buffer) <= 1024 * 1024, "API frame exceeded fixture limit")
        if self.native:
            length = int.from_bytes(self.buffer[:4], "big")
            value = self.codec.convert(decode=list(self.buffer[4:4 + length]))["value"]
            self.buffer = self.buffer[4 + length:]
        else:
            line, self.buffer = self.buffer.split(b"\n", 1)
            value = json.loads(line)
        self.evidence.write(json.dumps(value) + "\n")
        self.evidence.flush()
        return value

    def hello(self, client, **extra):
        self.send({"id": 1, "op": "hello", "game": "poe2", "client": client,
                   "envelope": 2, "transport": "protobuf", "interfaces": {"session": 2, "native": 1},
                   "features": [], **extra})
        reply = self.receive()
        require(reply.get("id") == 1 and reply.get("ok") is True
                and reply.get("compatible") is True and reply.get("game") == "poe2"
                and reply.get("envelope") == 2
                and reply.get("interfaces") == {"session": 2, "trade": 6, "checks": 1,
                                                "native": 1},
                f"real daemon contract mismatch: {reply}")
        self.native = True

    def snapshot(self, sequence):
        value = self.receive()
        require(value.get("event") == "session", "expected subscribed session event")
        require(value.get("game") == "poe2" and value.get("subscription") == 2,
                "subscription lost game/ID scope")
        require(value["data"]["sequence"] == sequence, "unexpected sample publication")
        return value["data"]

    def silence(self):
        require(not self.buffer, "unexpected buffered session notification")
        self.sock.settimeout(0.15)
        try:
            self.sock.recv(8192)
            raise RuntimeError("retry/heartbeat notified or disconnected subscriber")
        except socket.timeout:
            pass
        finally:
            self.sock.settimeout(8)


def execute(stage, root, evidence, report, codec_path):
    release = stage / "libexec/retinue_daemon"
    erts = only(release.glob("erts-*/bin"), "staged Erlang runtime")
    boot = only(release.glob("releases/*/start_clean.boot"), "clean boot file")
    ebins = sorted((release / "lib").glob("*/ebin"))
    for app in ("retinue_core", "wfcore", "poe2core", "retinue_daemon"):
        only((release / "lib").glob(f"{app}-*/ebin"), f"staged {app}")
    cli = stage / "bin/retinue"
    for executable in (cli, erts / "erl", erts / "epmd"):
        require(os.access(executable, os.X_OK), f"missing staged executable: {executable}")

    # Never inherit the user's HOME, Erlang cookie/flags, Retinue overrides, or session bus.
    env = {"PATH": f"{erts}:/usr/bin:/bin", "LANG": "C.UTF-8"}
    for name, leaf in {
        "HOME": "home", "XDG_CONFIG_HOME": "config", "XDG_DATA_HOME": "data",
        "XDG_CACHE_HOME": "cache", "XDG_STATE_HOME": "state", "XDG_RUNTIME_DIR": "run",
        "XDG_CONFIG_DIRS": "config-dirs", "XDG_DATA_DIRS": "data-dirs", "TMPDIR": "tmp",
    }.items():
        path = root / leaf
        path.mkdir(mode=0o700)
        env[name] = str(path)
    cookie = Path(env["HOME"]) / ".erlang.cookie"
    catalog = root / "cache/retinue/games/poe2/trade/enrichment.json"
    catalog.parent.mkdir(parents=True)
    catalog.write_text(json.dumps({
        "schema": 1,
        "bases": {"14": {"name": "Waystone (Tier 14)", "item_class": "Map", "domain": "area",
                         "tags": ["map_key_high", "default"]}},
        "mods": {"damage": {
            "name": "Painful", "generation_type": "prefix", "type": "MapMonsterDamageIncrease", "domain": "area",
            "required_level": 1, "stats": [{"id": "map_monsters_damage_+%"}],
            "spawn_weights": [{"tag": "map_key_high", "weight": 1}]
        }},
        "stats": [{"ids": ["map_monsters_damage_+%"], "English": []}]
    }))
    cookie.write_text(secrets.token_hex(24))
    cookie.chmod(0o400)
    socket_path = root / "api.sock"
    ready_path = root / "ready"
    env.update({
        "RETINUE_DAEMON_SOCKET": str(socket_path),
        "RETINUE_DAEMON_SCRIPT": "/bin/false",
        "RETINUE_COMMAND": "/bin/false",
        "RETINUE_INSTALL_ROOT": str(stage),
        "RETINUE_UPDATE_ROOT": str(stage),
        "RETINUE_BUILD_FLAVOR": (stage / "BUILD_FLAVOR").read_text().strip(),
        "RETINUE_PACKAGE_MANAGER": "standalone",
        "POE2_E2E_READY": str(ready_path),
        "ERL_CRASH_DUMP": str(evidence / "erl-crash.dump"),
        "ERL_AFLAGS": "+S 2:2 +A 2",
        "ERL_EPMD_ADDRESS": "127.0.0.1",
    })
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    require(port != 4369, "refusing default EPMD port")
    env["ERL_EPMD_PORT"] = str(port)
    report.update(stage=str(stage), root=str(root), epmd_port=port,
                  node="retinue_daemon@localhost", socket=str(socket_path))
    owned = []
    handles = []
    peer = publisher = None

    def spawn(name, command, stdin=subprocess.DEVNULL):
        log = (evidence / f"{name}.log").open("wb")
        handles.append(log)
        process = subprocess.Popen(command, cwd=root, env=env, stdin=stdin,
                                   stdout=log, stderr=subprocess.STDOUT)
        owned.append((name, process))
        return process

    def command(name, arguments, as_json=True):
        output = subprocess.run([str(cli), *arguments], cwd=root, env=env,
                                capture_output=True, timeout=10)
        (evidence / f"{name}.out").write_bytes(output.stdout)
        (evidence / f"{name}.err").write_bytes(output.stderr)
        require(output.returncode == 0, f"staged CLI failed: {name}; see {evidence}")
        return json.loads(output.stdout) if as_json else output.stdout.decode()

    def status(name):
        return command(name, ["--json", "poe2", "companion", "status"])

    def events(name):
        return command(name, ["--json", "poe2", "companion", "events"])

    try:
        codec_log = (evidence / "codec.log").open("wb")
        handles.append(codec_log)
        codec_process = subprocess.Popen([str(codec_path)], cwd=root, env=env,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=codec_log)
        owned.append(("codec", codec_process))
        handles.append(codec_process.stdout)
        codec = Codec(codec_process)
        epmd = spawn("epmd", [str(erts / "epmd"), "-port", str(port),
                              "-address", "127.0.0.1"])

        def epmd_ready():
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.1):
                    return True
            except OSError:
                return False

        await_ready(epmd_ready, epmd, "private EPMD")
        evaluation = (
            'ok = application:load(retinue_daemon), '
            'application:set_env(retinue_daemon, daemon_enabled, true), '
            'application:set_env(retinue_daemon, daemon_idle_shutdown, false), '
            'application:set_env(retinue_daemon, source_refresh_interval_ms, 0), '
            '{ok, _} = application:ensure_all_started(retinue_daemon), '
            'undefined = maps:get(refresh_timer, sys:get_state(wf_source_manager)), '
            'ok = file:write_file(os:getenv("POE2_E2E_READY"), <<"ready">>), '
            '"stop\\n" = io:get_line(""), '
            'ok = application:stop(retinue_daemon), halt(0).'
        )
        daemon = spawn("daemon", [str(erts / "erl"), "-noshell",
            "-boot", str(boot.with_suffix("")), "-sname", "retinue_daemon@localhost",
            "-kernel", "inet_dist_use_interface", "{127,0,0,1}",
            "-pa", *map(str, ebins), "-eval", evaluation], stdin=subprocess.PIPE)
        await_ready(ready_path.exists, daemon, "isolated production application", timeout=30)
        wire = (evidence / "subscription.jsonl").open("w")
        handles.append(wire)
        peer = Peer(socket_path, wire, codec)
        peer.hello("poe2-e2e", features=["item.inspect"])
        peer.send({"id": 197, "op": "market_catalog"})
        rejected = peer.receive()
        require(rejected.get("id") == 197 and rejected.get("ok") is False
                and "feature_not_negotiated" in str(rejected), f"Market not gated: {rejected}")
        buyer = Peer(socket_path, wire, codec)
        try:
            buyer.hello("poe2-market", interfaces={"trade": 6, "native": 1}, features=["trade.market"])
            for query in ({"id": 186, "op": "trade_item", "text": "test",
                           "recipes": [{"id": 1, "lower": -10, "upper": 50, "sections": ["explicit"]}]},
                          {"id": 187, "op": "market_share", "code": "bad"},
                          {"id": 190, "op": "market_link", "url": "bad"},
                          {"id": 191, "op": "market_search", "item": {"base": "Gold Ring"}, "min_price": 1},
                          {"id": 194, "op": "exchange_catalog"},
                          {"id": 195, "op": "exchange_search", "league": "Standard",
                           "have": ["exalted"], "want": ["divine"]}):
                buyer.send(query)
                denied = buyer.receive()
                require(denied.get("id") == query["id"] and denied.get("ok") is False
                        and "feature_not_negotiated" in str(denied), f"Market extension not gated: {denied}")
            buyer.send({"id": 196, "op": "market_search", "item": {"base": "Gold Ring"},
                        "groups": [{"mode": "and", "filters": [{"id": "explicit.life", "min": 35}]}]})
            filtered = buyer.receive()
            require(filtered.get("id") == 196 and filtered.get("ok") is False
                    and "feature_not_negotiated" in str(filtered), f"Market filters not gated: {filtered}")
            buyer.send({"id": 198, "op": "market_search", "item": {"base": ""}, "max_price": 1.5})
            invalid = buyer.receive()
            require(invalid.get("id") == 198 and invalid.get("ok") is False
                    and "invalid_trade_request" in str(invalid), f"Bad Market identity accepted: {invalid}")
        finally:
            buyer.sock.close()
        exchange = Peer(socket_path, wire, codec)
        try:
            exchange.hello("poe2-exchange", interfaces={"trade": 6, "native": 1},
                           features=["trade.market.exchange", "trade.market.links", "trade.market.share",
                                     "trade.rates", "trade.profiles"])
            exchange.send({"id": 186, "op": "trade_item", "text": "Rarity: Rare\nBlood Ring\nGold Ring",
                           "recipes": [{"id": 1, "lower": 35, "upper": -10, "sections": []}]})
            invalid = exchange.receive()
            require(invalid.get("id") == 186 and invalid.get("ok") is False
                    and "invalid_trade_request" in str(invalid), f"Invalid profile accepted: {invalid}")
            exchange.send({"id": 187, "op": "trade_rates", "search_id": "expired",
                           "currencies": ["exalted", "divine"]})
            missing = exchange.receive()
            require(missing.get("id") == 187 and missing.get("ok") is False
                    and "search_expired" in str(missing), f"Missing rate source accepted: {missing}")
            exchange.send({"id": 188, "op": "market_share", "code": "exile-market:2:" + "A" * (192 * 1024)})
            invalid = exchange.receive()
            require(invalid.get("id") == 188 and invalid.get("ok") is False
                    and "unsupported_market_share_version" in str(invalid), "Share frame rejected before decode")
            exchange.send({"id": 189, "op": "market_link",
                           "url": "https://pathofexile2.com/trade/search/poe2/Standard/ABC123"})
            invalid = exchange.receive()
            require(invalid.get("id") == 189 and invalid.get("ok") is False
                    and "result_id_is_not_a_trade_query" in str(invalid), f"Bad link reply: {invalid}")
            for request_id in (192, 193):
                exchange.send({"id": request_id, "op": "exchange_search", "have": ["exalted"], "want": []})
                invalid = exchange.receive()
                require(invalid.get("id") == request_id and invalid.get("ok") is False
                        and "invalid_trade_request" in str(invalid), f"Empty Exchange side accepted: {invalid}")
        finally:
            exchange.sock.close()
        waystone = "Item Class: Waystones\nRarity: Magic\nPainful Waystone (Tier 14)\n" \
                   "--------\nItem Level: 80\n--------\n{ Prefix Modifier \"Painful\" (Tier: 1) }\n" \
                   "20(20-24)% increased Monster Damage"
        peer.send({"id": 199, "op": "inspect_item", "text": waystone})
        first = peer.receive()
        item = first["data"]["item"]
        require(first.get("id") == 199 and item["waystone_catalog"] == "loading"
                and item["modifiers"][0]["text"] == "20(20-24)% increased Monster Damage",
                f"cold Waystone lookup should immediately return the item: {first}")
        peer.send({"id": 200, "op": "inspect_item", "text": waystone, "await_catalog": True})
        checked = peer.receive()
        item = checked["data"]["item"]
        require(checked.get("id") == 200 and item["waystone_catalog"] == "ready"
                and item["modifiers"][0]["warning_id"] == "MapMonsterDamageIncrease"
                and item["modifiers"][0]["warning_roll"] == 20,
                f"Waystone lookup failed without the trade interface: {checked}")
        peer.send({"id": 201, "op": "inspect_item", "text":
                   "Item Class: Spears\nRarity: Normal\nIron Spear\n--------\n"
                   "Physical Damage: 10-20\nAttacks per Second: 1.50\n--------\nItem Level: 12"})
        details = peer.receive()
        require(details.get("id") == 201 and details.get("dataset") == "inspect_item"
                and details["data"]["item"]["properties"][0]["text"] == "DPS: 22.5",
                f"inspection failed without trade interface: {details}")
        peer.send({"id": 2, "op": "subscribe", "dataset": "session"})
        subscribed = peer.receive()
        require(subscribed.get("id") == 2 and subscribed.get("ok") is True,
                "session subscription rejected")
        require(subscribed["data"]["schema"] == 2 and subscribed["data"]["events"] == [],
                "isolated daemon has unexpected schema/history")
        publisher = Peer(socket_path, wire, codec)
        publisher.hello("poe2companion", mode="watch", pid=os.getpid(), features=["session.progress"])
        report["synthetic_publisher"] = True

        def publish(data, unchanged=False):
            request_id = data["sequence"] + 10
            publisher.send({"id": request_id, "op": "publish", "dataset": "session", "data": data})
            reply = publisher.receive()
            require(reply.get("id") == request_id and reply.get("ok") is True,
                    f"sample rejected: {reply}")
            if data["sequence"] == 2:
                baseline = {"elapsed_seconds": 0, "net_xp": 0, "net_gold": 0, "deaths": 0}
                require(reply["data"].get("progress") == {
                    "observed_at": data["observed_at"], **baseline,
                    "area": {**data["snapshot"]["area"], **baseline},
                    "activity": {"town_seconds": 0, "field_seconds": 0, "completed": 0, "recent": []},
                }, f"missing or invalid XP baseline: {reply}")
            if unchanged:
                require(reply["data"].get("unchanged") is True, "unchanged sample changed revision")
                peer.silence()
                return reply["data"]
            return peer.snapshot(data["sequence"])

        waiting = publish(sample(1, "waiting"))
        require(waiting["current"] is None and waiting["process"] is None
                and waiting["events"] == [], "waiting fabricated native state")
        observed_sample = sample(2)
        invalid_sample = {**observed_sample, "raw": "DO_NOT_FORWARD"}
        try:
            codec.convert(game="poe2", encode={"op": "publish", "dataset": "session", "data": invalid_sample})
            raise AssertionError("typed publisher accepted an unknown field")
        except RuntimeError as error:
            require("unknown field" in str(error), f"unexpected codec rejection: {error}")
        observed = publish(observed_sample)
        require(observed["current"] == sample(2)["snapshot"], "native projection/allowlist mismatch")
        require([event["kind"] for event in observed["events"]] ==
                ["state", "area", "character", "xp", "level", "gold", "panel"],
                "initial native events mismatch")
        connected = status("status-initial")
        require(len(connected["observers"]) == 1 and connected["observers"][0]["os_pid"] == os.getpid()
                and connected["observers"][0]["mode"] == "watch", "wrong fixture publisher connection")

        partial = sample(3)
        partial["snapshot"]["player"].update(gold=None, life=None)
        partial["snapshot"].update(area=None, panels={"inventory": None},
                                   issues=[{"field": "life", "reason": "unreadable component"}])
        incomplete = publish(partial)
        require(incomplete["current"] == partial["snapshot"]
                and incomplete["events"] == observed["events"], "unknown read fabricated events")
        zero = sample(4)
        zero["snapshot"]["player"]["life"] = 0
        recovered = publish(zero)
        require(not any(event["kind"] == "death" for event in recovered["events"]),
                "unknown-to-zero life fabricated death")
        publish(sample(5))
        dead = sample(6)
        dead["snapshot"]["player"].update(life=0, experience=1800, level=3, gold=99)
        dead["snapshot"]["entities"]["unique_monsters"][0]["life"] = 0
        dead["snapshot"]["panels"].update(inventory=True, stash=False)
        observed = publish(dead)
        deaths = [event for event in observed["events"] if event["kind"] == "death"]
        require(len(deaths) == 1 and deaths[0]["from"] == 100 and deaths[0]["to"] == 0
                and deaths[0]["character"] == "ExampleCharacter", "death transition mismatch")
        unique_deaths = [event for event in observed["events"] if event["kind"] == "unique_monster_death"]
        require(len(unique_deaths) == 1 and unique_deaths[0]["name"] == "Example Unique"
                and "killer" not in unique_deaths[0], "unique monster death/attribution mismatch")
        for event in observed["events"]:
            require({"kind", "stream", "sequence", "observed_at", "process", "from", "to"} <= set(event),
                    "normalized event lacks native identity")
            require(event["process"] == {"pid": 42, "started": 1000}, "event process identity mismatch")
        cache = Path(env["XDG_CACHE_HOME"]) / "retinue/games/poe2/session.json"
        cache_before = (cache.read_bytes(), cache.stat().st_mtime_ns, cache.stat().st_ino)
        ack = publish(dead, unchanged=True)
        require(ack["revision"] == observed["revision"], "retry changed revision")
        require(ack["progress"]["deaths"] == 1 and ack["progress"]["net_gold"] == 57
                and ack["progress"]["net_xp"] == 1200 and ack["progress"]["elapsed_seconds"] == 120
                and ack["progress"]["area"]["deaths"] == 1, "retry changed recap totals")
        heartbeat = dict(dead, sequence=7, observed_at=dead["observed_at"] + 30000)
        ack = publish(heartbeat, unchanged=True)
        require(ack["revision"] == observed["revision"], "heartbeat changed revision")
        progress = ack["progress"]
        # Sample 3 lost area identity. Its 30 seconds belong to neither visit.
        require(progress["elapsed_seconds"] == 150 and progress["area"]["elapsed_seconds"] == 90
                and progress["activity"] == {
                    "field_seconds": 120, "town_seconds": 0, "completed": 1,
                    "recent": [{**observed_sample["snapshot"]["area"], "elapsed_seconds": 30,
                                "net_xp": 0, "net_gold": 0, "deaths": 0}],
                }, f"heartbeat visit accounting mismatch: {progress}")
        require(cache_before == (cache.read_bytes(), cache.stat().st_mtime_ns, cache.stat().st_ino),
                "retry/heartbeat rewrote durable projection")
        refreshed = status("status-heartbeat")
        require(refreshed["sequence"] == 7 and refreshed["observed_at"] == heartbeat["observed_at"]
                and refreshed["updated_at"] == observed["updated_at"], "heartbeat read time mismatch")
        failed = publish(sample(8, "error"))
        require(failed["current"] is None and failed["error"] == "layout unresolved"
                and failed["events"] == observed["events"], "failed read fabricated state")
        zero = sample(9)
        zero["snapshot"]["player"]["life"] = 0
        publish(zero)
        replaced = sample(10)
        replaced["process"]["started"] += 1
        replaced["snapshot"]["player"]["life"] = 0
        observed = publish(replaced)
        require(len([event for event in observed["events"] if event["kind"] == "death"]) == 1,
                "failed read or process replacement fabricated death")
        current = observed["current"]
        connected = status("status-observed")
        require(connected["current"] == current and len(connected["observers"]) == 1,
                "staged CLI status differs from subscribed snapshot")
        require(events("events-observed") == observed["events"], "staged CLI events differ")
        status_text = command("status-text", ["--utc", "poe2", "companion", "status"], False)
        event_text = command("events-text", ["--utc", "poe2", "companion", "events"], False)
        require(all(part in status_text for part in ("PoE2 native session", "The Riverbank",
                "ExampleCharacter", "Huntress", "level: 2", "XP: 600", "gold: 42", "inventory: closed")),
                "human-readable status lacks native details")
        require("ExampleCharacter" in event_text and "Death:" in event_text
                and "2026-" in event_text and ".000Z" in event_text,
                "human-readable events missing native details/UTC timestamps")

        publisher.sock.close()
        publisher = None
        disconnected = status("status-disconnected")
        require(disconnected["observers"] == [] and disconnected["current"] == current,
                "disconnect did not retain evidence and clear connection")
        persisted = json.loads(cache.read_bytes())
        require(persisted["schema"] == 2 and persisted["events"] == observed["events"]
                and persisted["current"] == current, "isolated persistence mismatch")
        public = json.dumps([observed, connected, disconnected, persisted]) + status_text + event_text
        require("DO_NOT_FORWARD" not in public, "unknown native fields leaked")
        report.update(event_count=len(observed["events"]), death_count=1,
                      checks=["native_schema", "waiting", "partial_reads", "no_false_death", "allowlist",
                              "retry_dedup", "quiet_heartbeat", "heartbeat_read_time",
                              "process_replacement", "subscription", "staged_cli_json_and_text",
                              "isolated_persistence", "publisher_disconnect"])
    finally:
        failed = sys.exc_info()[0] is not None
        signal.alarm(0)
        if peer is not None:
            peer.sock.close()
        if publisher is not None:
            publisher.sock.close()
        forced = []
        for name, process in reversed(owned):
            if process.poll() is None:
                try:
                    if name == "daemon":
                        process.stdin.write(b"stop\n")
                        process.stdin.flush()
                    else:
                        process.terminate()
                    process.wait(timeout=5)
                except (OSError, subprocess.TimeoutExpired):
                    forced.append(name)
                    process.kill()
                    process.wait(timeout=5)
            if process.stdin is not None:
                process.stdin.close()
        for handle in handles:
            handle.close()
        report["owned_processes_stopped"] = all(p.poll() is not None for _, p in owned)
        report["owned_process_ids"] = {name: p.pid for name, p in owned}
        report["process_exit_codes"] = {name: p.returncode for name, p in owned}
        report["forced_cleanup"] = forced
        with socket.socket() as probe:
            probe.settimeout(0.5)
            report["private_epmd_closed"] = probe.connect_ex(("127.0.0.1", port)) != 0
        report["api_socket_removed"] = not socket_path.exists()
        if not failed:
            require(not forced, f"cleanup required forced termination: {forced}")
            if "daemon" in report["process_exit_codes"]:
                require(report["process_exit_codes"]["daemon"] == 0, "isolated daemon shutdown failed")
            require(report["private_epmd_closed"], "private EPMD endpoint still accepting connections")
            require(report["api_socket_removed"], "isolated API socket not removed")


def report_directory(output):
    if output is not None:
        output = output.resolve()
        output.mkdir(mode=0o700, parents=True)
        return output
    parent = REPOSITORY / "research/retinue/tests/poe2"
    parent.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%dT%H%M%SZ-", time.gmtime())
    return Path(tempfile.mkdtemp(prefix=stamp, dir=parent))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path,
                        default=REPOSITORY / "prod")
    parser.add_argument("--output", type=Path, help="new directory for retained reports")
    parser.add_argument("--codec", type=Path,
                        default=REPOSITORY / "_build/cargo/debug/examples/fixture-codec",
                        help="retinue-protocol fixture-codec example (built by make test-poe2)")
    args = parser.parse_args(argv)
    evidence = report_directory(args.output)
    report = {"result": "failed", "evidence": str(evidence)}

    def expired(_signum, _frame):
        raise TimeoutError("PoE2 E2E exceeded 60-second deadline")

    def interrupted(_signum, _frame):
        raise InterruptedError("PoE2 E2E interrupted")

    signal.signal(signal.SIGALRM, expired)
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    # AF_UNIX socket paths must stay short even in a deeply nested checkout.
    with tempfile.TemporaryDirectory(prefix="rpoe-", dir="/tmp") as temporary:
        root = Path(temporary)
        signal.alarm(60)
        try:
            execute(args.stage.resolve(), root, evidence, report, args.codec.resolve())
            report["result"] = "passed"
        except Exception as error:
            report["error"] = str(error)
        finally:
            signal.alarm(0)
            (evidence / "report.json").write_text(json.dumps(report, indent=2) + "\n")
            for name in ("cache", "state"):
                if (root / name).is_dir():
                    shutil.copytree(root / name, evidence / name)
    print(f"poe2 e2e: {report['result']}; evidence: {evidence}")
    if report["result"] != "passed":
        print(report["error"])
    return 0 if report["result"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
