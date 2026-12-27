"""Measure end-to-end service reads on private data without instrumenting the binary.

Requires Python protobuf and protoc. The only input file is public ExportRecipes_en.json.
Generate the protocol classes in memory so timing excludes protoc and diagnostic rendering.
"""
import argparse
import base64
import contextlib
import hashlib
import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import tempfile
import time
import zlib

from google.protobuf import descriptor_pb2, descriptor_pool, message_factory

ROOT = Path(__file__).resolve().parents[2]
now = time.perf_counter_ns


def schema(protoc):
    directory = ROOT / "src/protocol"
    raw = subprocess.check_output(
        [protoc, f"-I{directory}", "--include_imports", "--descriptor_set_out=/dev/stdout",
         directory / "service.proto"])
    pool = descriptor_pool.DescriptorPool()
    for file in descriptor_pb2.FileDescriptorSet.FromString(raw).file:
        pool.Add(file)
    def message(name):
        descriptor = pool.FindMessageTypeByName("retinue.local.v1." + name)
        return message_factory.GetMessageClass(descriptor)
    return message("Request"), message("Response")


def packet(request):
    body = request.SerializeToString()
    if len(body) > 65536:
        raise ValueError("request exceeds the ordinary service frame budget")
    return struct.pack("!I", len(body)) + body


def receive(peer):
    def read(count):
        data = bytearray(count)
        remaining = memoryview(data)
        while remaining:
            size = peer.recv_into(remaining)
            if not size:
                raise EOFError("incomplete response")
            remaining = remaining[size:]
        return data
    size, = struct.unpack("!I", read(4))
    if not 0 < size <= 4 << 20:
        raise ValueError("invalid response size")
    return read(size)


def memory(pid):
    # The supervisor and its generation share executable pages. PSS across
    # both describes footprint more accurately than adding their RSS values.
    fields = ("Rss", "Pss", "Private_Clean", "Private_Dirty")
    processes = [pid, *map(int, Path(f"/proc/{pid}/task/{pid}/children").read_text().split())]
    result = {}
    for i, proc in enumerate(processes):
        rows = Path(f"/proc/{proc}/smaps_rollup").read_text().splitlines()
        usage = {
            key: int(value.split()[0]) for row in rows
            for key, _, value in [row.partition(":")] if key in fields}
        # High water marks are per process. Their peaks need not be simultaneous.
        status = Path(f"/proc/{proc}/status").read_text().splitlines()
        usage["VmHWM"] = next(int(row.split()[1]) for row in status if row.startswith("VmHWM:"))
        result["generation" if i else "supervisor"] = usage
    return result


def two_builds():
    # Fixed drains keep the measurement independent of remote mod catalogs.
    slots = [dict(id=str(i), role="mod") for i in range(8)]
    members = []
    for name, offset in (("first", 0), ("second", 4)):
        mods = [dict(slot=s["id"], drain=10, fixed=True,
                     polarity="madurai" if (i + offset) % 8 < 6 else "vazarin")
                for i, s in enumerate(slots)]
        members.append(dict(id=name, mods=mods))
    return dict(capacity=60, slots=slots, members=members)


def player_fixture(directory):
    """Several large verified partitions, a much smaller index, no account data."""
    directory.mkdir()
    files, stacks = [], []
    for part in ("Components", "Resources", "Mods", "Relics"):
        rows = []
        for i in range(1024):
            key = f"/Fixture/{part}/{i:04d}"
            stacks.append(dict(ItemType=key, ItemCount=i+1))
            rows.append(dict(uniqueName=key, name=f"Label {i:04d} {part}",
                             levels=[dict(description="x" * 448, rank=j) for j in range(12)]))
        raw = json.dumps(rows, separators=(",", ":")).encode()
        path = directory / f"{part}.json"
        path.write_bytes(raw)
        digest = base64.b64encode(hashlib.sha256(raw).digest()).decode()
        files.append(dict(path="/data/json/" + path.name, size=len(raw), integrity="sha256-" + digest))
    index = dict(package="@wfcd/items", prefix="/data/json/", version="1.0.0", files=files)
    (directory / "index.json").write_text(json.dumps(index))
    inventory = json.dumps(dict(raw=dict(MiscItems=stacks)), separators=(",", ":")).encode()
    return struct.pack("<I", len(inventory)) + zlib.compress(inventory), len(stacks)


def run(opts, root, stack):
    Request, Response = schema(opts.protoc)
    catalog = opts.recipes.read_bytes()
    records = json.loads(catalog)["ExportRecipes"]
    materials = sorted({part["ItemType"] for row in records for part in row["ingredients"]})
    if not materials:
        raise ValueError("empty recipe catalog")
    (root / "warframe").mkdir()
    (root / "warframe/ExportRecipes_en.json").write_bytes(catalog)
    if opts.residency:
        source, count = player_fixture(root / "warframe/items")
    results = {"workload": 3 if opts.residency else 2, "binary": hashlib.sha256(opts.daemon.read_bytes()).hexdigest(),
               "catalog": hashlib.sha256(catalog).hexdigest(), "recipes": len(records),
               "materials": len(materials), "ns": {}, "memoryKiB": {}}
    timings = results["ns"]
    memory_samples = results["memoryKiB"]

    def connect():
        peer = stack.enter_context(socket.socket(socket.AF_UNIX))
        peer.settimeout(10)
        peer.connect(str(root / "service-v1.sock"))
        return peer

    def check(raw, expected):
        reply = Response.FromString(raw)
        if reply.id != 1 or reply.WhichOneof("result") != expected:
            raise ValueError(f"expected {expected}; got {reply.WhichOneof('result')}: {reply.error}")
        return getattr(reply, expected)

    def exchange(peer, request, expected, metric=None):
        start = now()
        peer.sendall(request)
        raw = receive(peer)
        duration = now() - start
        if metric:
            timings.setdefault(metric, []).append(duration)
        return check(raw, expected)

    start = now()
    server = subprocess.Popen([opts.daemon, "--directory", root], stdout=subprocess.PIPE)
    def stop():
        server.terminate()
        try:
            rc = server.wait(timeout=10)
        except subprocess.TimeoutExpired:
            server.kill()
            server.wait()
            raise
        if rc:
            raise RuntimeError(f"service exited with {rc}")
    stack.callback(stop)
    if not select.select([server.stdout], [], [], 10)[0] or server.stdout.readline().strip() != b"ready":
        raise RuntimeError("service failed to start")
    timings["startup"] = [now() - start]
    memory_samples["cold"] = memory(server.pid)
    producer, client = connect(), connect()
    pid = os.getpid()
    ticks = int(Path("/proc/self/stat").read_text().rsplit(")", 1)[1].split()[19])
    def request(**fields):
        return packet(Request(version=1, id=1, **fields))
    exchange(producer, request(attach_game=dict(pid=pid, start_ticks=ticks, game="WARFRAME")), "game_lease")
    watch = request(watch_foundry={})
    initial = exchange(client, watch, "foundry", "cold_foundry")
    if len(initial.recipes) != len(records) or initial.observed:
        raise ValueError("wrong initial recipe generation")
    query = request(read_dataset=dict(dataset="inventory", order="owned", descending=True, limit=50))
    status = request(read_session=dict(game="WARFRAME"))

    def publish(sequence, metric="publish_stock"):
        updates = [dict(item=key, owned=sequence if not i else i) for i, key in enumerate(materials)]
        parts = [updates[i:i+192] for i in range(0, len(updates), 192)]
        messages = [request(observe_stock=dict(sequence=sequence, part=i, more=i+1 < len(parts), counts=rows))
                    for i, rows in enumerate(parts)]
        start = now()
        for i, msg in enumerate(messages):
            receipt = exchange(producer, msg, "stock_receipt")
            if receipt.published != (i+1 == len(messages)):
                raise ValueError("partial stock publication")
        if sequence > 1:
            timings.setdefault(metric, []).append(now() - start)
        return len(parts)

    results["packets"] = publish(1)
    baseline = exchange(client, watch, "foundry", "first_observed")
    cursor = baseline.cursor
    if not baseline.observed:
        raise ValueError("missing stock baseline")
    memory_samples["active"] = memory(server.pid)
    readers = [connect() for _ in range(4)]
    for i in range(opts.samples):
        exchange(client, status, "session", "session")
        exchange(client, watch, "foundry", "warm_baseline")
        publish(i+2)
        update = exchange(client, request(watch_foundry=dict(applied=cursor)), "foundry", "project_delta")
        if update.base != cursor:
            raise ValueError("wrong predecessor")
        cursor = update.cursor
        exchange(client, query, "dataset_page", "inventory_order")
        start = now()
        for peer in readers:
            peer.sendall(query)
        pages = [receive(peer) for peer in readers]
        timings.setdefault("four_inventory_reads", []).append(now() - start)
        for raw in pages:
            check(raw, "dataset_page")
        if (i+1) & i == 0:
            memory_samples[str(i+1)] = memory(server.pid)
    memory_samples["final"] = memory(server.pid)
    plan = request(plan_build=dict(loadout=two_builds()))

    def verify_plan(value):
        if value.status != value.OPTIMAL or value.cost != 4 or len(value.builds) != 2:
            raise ValueError("two builds should fit with four shared polarities")

    # Compare a standalone solve with the same solve alongside two readers.
    # Time from dispatch to receipt of the last byte. Decode only after all
    # three are received, and rotate dispatch order to avoid favoring one.
    for i in range(opts.samples):
        verify_plan(exchange(readers[1], plan, "forma_plan", "plan"))
        publish(opts.samples + i + 2, "mixed_publish")
        delta = request(watch_foundry=dict(applied=cursor))
        work = [(client, delta, "foundry"), (readers[0], query, "dataset_page"),
                (readers[1], plan, "forma_plan")]
        first = i % len(work)
        pending = {}
        replies = {}
        start = now()
        for peer, message, kind in work[first:] + work[:first]:
            peer.sendall(message)
            pending[peer] = kind
        while pending:
            ready = select.select(list(pending), [], [], 10)[0]
            if not ready:
                raise TimeoutError(f"waiting for {list(pending.values())}")
            for peer in ready:
                kind = pending.pop(peer)
                replies[kind] = receive(peer)
                duration = now() - start
                timings.setdefault("mixed_" + kind, []).append(duration)
        timings.setdefault("mixed_all", []).append(duration)
        verify_plan(check(replies["forma_plan"], "forma_plan"))
        check(replies["dataset_page"], "dataset_page")
        update = check(replies["foundry"], "foundry")
        if update.base != cursor:
            raise ValueError("wrong mixed projection predecessor")
        cursor = update.cursor
    memory_samples["mixed"] = memory(server.pid)
    if opts.residency:
        seq = 2 * opts.samples + 2
        receipt = exchange(producer, request(observe_stock=dict(
            sequence=seq, baseline=seq, inventory_source=source)), "stock_receipt")
        if not receipt.published:
            raise ValueError("missing synthetic player observation")
        def player(order, field, metric):
            msg = request(read_dataset=dict(dataset="player", filter="type=player_stack",
                                            fields=[field], order=order, limit=50))
            page = exchange(client, msg, "dataset_page", metric)
            if page.total != count or len(page.rows) != 50:
                raise ValueError("wrong player population")
            if field == "name" and page.rows[0].values[0].text != "Label 0000 Components":
                raise ValueError("catalog names not resolved before ordering")

        player("id", "live", "player_without_names")
        memory_samples["before_names"] = memory(server.pid)
        player("name", "name", "cold_names")
        memory_samples["cold_names"] = memory(server.pid)
        for _ in range(opts.samples):
            player("name", "name", "warm_names")
        memory_samples["warm_names"] = memory(server.pid)
    for peer in [*readers, client, producer]:
        peer.close()
    # This is a direct server, not the socket-activated service that exits on idle.
    time.sleep(1)
    memory_samples["disconnected_1s"] = memory(server.pid)
    if opts.residency:
        for delay, elapsed in ((6, 7), (58, 65)):
            time.sleep(delay)
            memory_samples[f"disconnected_{elapsed}s"] = memory(server.pid)
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("daemon", type=Path)
    parser.add_argument("recipes", type=Path)
    parser.add_argument("--protoc", default="protoc")
    parser.add_argument("--samples", type=int, default=64)
    parser.add_argument("--residency", action="store_true",
                        help="add synthetic player and catalog queries, then observe 65 seconds of idle time")
    args = parser.parse_args()
    if args.samples <= 0:
        parser.error("positive sample count required")
    with tempfile.TemporaryDirectory() as folder, contextlib.ExitStack() as stack:
        report = run(args, Path(folder), stack)
    print(json.dumps(report))
