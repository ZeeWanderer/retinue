"""Game identity, command credit and evidence across publisher lifetimes."""
import json
import re
import select
import subprocess
import time
import unittest

from foundry import attach
import notifications as n


class Sessions(n.Harness, unittest.TestCase):
    def lease(self, game="WARFRAME"):
        owner = self.connect()
        result = attach(owner, game=game)
        self.assertIn("game_lease", result)
        return owner, result.split("{", 1)[1].split("}", 1)[0]

    def reader(self, lease):
        reader = self.connect()
        reader.sendall(n.encode(f"watch_command {{ owner {{ {lease} }} }}"))
        return reader

    def sample(self, reader, owner, count=19):
        dispatch = n.receive(reader)
        self.assertIn("SAMPLE_COLLECTORS", dispatch)
        ticket = re.search(r"ticket: (\d+)", dispatch).group(1)
        response = f"""command_result {{
            ticket:{ticket} applied:true
            sample {{observed_ms:1000 active:true updates:{count}
                    queue {{items:1 dropped_items:3}} interval {{count:2 total_us:14000 max_us:8000}}
                    work {{count:2 total_us:500}} delay {{}} decode {{}} debug_queue {{}}}}
        }}"""
        self.assertIn("receipt", self.query(response, owner))

    def test_collectors_snapshot_and_cli_completion(self):
        args = [n.client, "--socket", self.path, "--json", "warframe", "collectors"]
        for flags in ([], ["--seconds", "1"], ["--watch", "--seconds", "1801"]):
            result = subprocess.run([*args, *flags], capture_output=True, timeout=4)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(result.stdout)
        owner, lease = self.lease()
        for flags in ([], ["--watch", "--seconds", "1"]):
            listener = self.reader(lease)
            with subprocess.Popen([*args, *flags], stdout=subprocess.PIPE, stderr=subprocess.PIPE) as task:
                self.sample(listener, owner)
                out, err = task.communicate(timeout=4)
                self.assertEqual(task.returncode, 0, err)
            rows = [json.loads(line) for line in out.splitlines()]
            self.assertEqual(rows[0]["sample"]["queue"]["dropped_items"], 3)
            self.assertEqual(rows[0]["sample"]["interval"]["max_us"], 8000)
            self.assertNotIn("health", self.query("read_session {game:WARFRAME}"))
            if flags:
                self.assertEqual([row["watch"]["state"] for row in rows], ["running", "completed"])
                self.assertEqual(rows[0]["watch"]["id"], rows[1]["watch"]["id"])
                self.assertNotIn("sample", rows[1])
            else:
                self.assertEqual(rows[0]["jobs"], [])
                self.assertNotIn("watch", rows[0])

    def test_collector_slow_reader_credits_and_external_cancellation(self):
        owner, lease = self.lease()
        watch = self.connect()
        watch.sendall(n.encode("read_collectors { action:START seconds:60 }"))
        self.sample(self.reader(lease), owner)
        job = re.search(r'id: "([^"]+)"', n.receive(watch)).group(1)
        next_op = f'read_collectors {{ action:NEXT job:"{job}" }}'
        self.assertIn("EXPIRED", self.query(next_op))
        listener = self.reader(lease)
        self.assertFalse(select.select([listener], [], [], 1.15)[0], "uncredited poll")
        watch.sendall(n.encode(next_op))
        self.sample(listener, owner, 92)
        report = n.receive(watch)
        self.assertIn("updates: 92", report)
        self.assertIn("samples: 2", report)
        self.assertRegex(report, r"skipped: [1-9]")
        watch.sendall(n.encode(next_op))
        result = subprocess.run([n.client, "--socket", self.path, "warframe", "collectors", "--stop", job],
                                capture_output=True, timeout=4)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"cancelled", result.stdout)
        self.assertIn("CANCELLED", n.receive(watch))
        self.assertIn("EXPIRED", self.query(f'read_collectors {{ action:STOP job:"{job}" }}'))

    def test_collector_coalescing_disconnect_and_producer_loss(self):
        owner, lease = self.lease()
        for body in ("action:START", "action:START seconds:1801", "action:NEXT", "action:SNAPSHOT seconds:1"):
            self.assertIn("INVALID", self.query(f"read_collectors {{ {body} }}"))
        self.assertIn("INVALID", self.query("command { game:WARFRAME action:SAMPLE_COLLECTORS }"))
        self.assertIn("CONFLICT", self.query("read_collectors { action:SNAPSHOT }", owner))
        start = "read_collectors { action:START seconds:60 }"
        clients = [self.connect() for _ in range(4)]
        for client in clients:
            client.sendall(n.encode(start))
        until = time.monotonic()+2
        while "pending_requests: 4" not in self.query("read_service {}"):
            self.assertLess(time.monotonic(), until)
        self.assertIn("BUSY", self.query(start))
        self.sample(self.reader(lease), owner)
        jobs = [re.search(r'id: "([^"]+)"', n.receive(c)).group(1) for c in clients]
        self.assertEqual(len(set(jobs)), 4)
        clients[0].close()
        probe = self.connect()
        probe.sendall(n.encode("read_collectors {action:SNAPSHOT}"))
        self.sample(self.reader(lease), owner)
        status = n.receive(probe)
        self.assertEqual(status.count("state: RUNNING"), 3)
        self.assertIn("state: CANCELLED", status)
        for c, job in zip(clients[1:], jobs[1:]):
            c.sendall(n.encode(f'read_collectors {{ action:NEXT job:"{job}" }}'))
        reader = self.reader(lease)
        dispatch = n.receive(reader)
        ticket = re.search(r"ticket: (\d+)", dispatch).group(1)
        owner.close()
        for c in clients[1:]:
            self.assertIn("EXPIRED", n.receive(c))
        fresh, _ = self.lease()
        self.assertIn("EXPIRED", self.query(f"command_result {{ticket:{ticket} applied:true}}", fresh))
        self.assertIn("EXPIRED", self.query(f'read_collectors {{action:STOP job:"{jobs[1]}"}}'))

    def test_rotation_keeps_seed_in_session_and_pools_by_build(self):
        owner, _ = self.lease()
        key = "a"*64
        other = "b"*64
        pools = f'build:"{key}" suits:"a" primaries:"b" secondaries:"c" melees:"d"'
        publish = f'observe_rotation {{ build:"{key}" seed:77 pools {{ {pools} }} }}'
        self.assertIn("CONFLICT", self.query(publish))
        self.assertIn("INVALID", self.query(publish.replace(key, other, 1), owner))
        self.assertIn("receipt", self.query(publish, owner))
        live = self.query("read_rotation {}")
        self.assertIn("seed: 77", live)
        self.assertIn("pools {", live)
        self.assertNotIn("pools", self.query(f'read_rotation {{ build:"{other}" }}'))
        owner.close()
        until = time.monotonic()+3
        while "EXPIRED" not in self.query("read_rotation {}"):
            self.assertLess(time.monotonic(), until)
        cached = self.query(f'read_rotation {{ build:"{key}" }}')
        self.assertIn("pools {", cached)
        self.assertNotIn("seed", cached)
        self.stop()
        self.start()
        self.assertIn("EXPIRED", self.query("read_rotation {}"))
        self.assertEqual(cached, self.query(f'read_rotation {{ build:"{key}" }}'))

    def test_control_is_fenced_by_game_and_lease(self):
        wf, lease = self.lease()
        poe, _ = self.lease("POE2")
        listener = self.reader(lease)
        self.assertIn("BUSY", self.query("command { game:POE2 action:HUD_SHOW }"))
        requester = self.connect()
        requester.sendall(n.encode("command { game:WARFRAME action:HUD_SHOW }"))
        command = n.receive(listener)
        self.assertIn("HUD_SHOW", command)
        ticket = re.search(r"ticket: (\d+)", command).group(1)
        result = f"command_result {{ ticket:{ticket} applied:true }}"
        self.assertIn("EXPIRED", self.query(result, poe))
        self.assertIn("receipt", self.query(result, wf))
        self.assertIn("applied: true", n.receive(requester))
        self.assertIn("EXPIRED", self.query(result, wf))
        watch = self.reader(lease)
        wf.close()
        self.assertIn("EXPIRED", n.receive(watch))
        fresh, other = self.lease()
        self.assertNotEqual(lease, other)
        self.assertIn("EXPIRED", n.receive(self.reader(lease)))
        self.assertIn("EXPIRED", self.query(result, fresh))
        self.assertIn("session", self.query("read_session { game:POE2 }"))

    def test_disconnect_interrupts_command_and_no_delivery_to_replacement(self):
        wf, lease = self.lease()
        watch = self.reader(lease)
        requester = self.connect()
        requester.sendall(n.encode("command { game:WARFRAME action:OVERLAY_HIDE }"))
        self.assertIn("OVERLAY_HIDE", n.receive(watch))
        wf.close()
        self.assertIn("EXPIRED", n.receive(requester))
        self.lease()
        self.assertIn("BUSY", self.query("command { game:WARFRAME action:OVERLAY_HIDE }"))

    def test_only_exercised_checks_can_resolve_an_incident(self):
        read = "read_incidents { game:WARFRAME }"
        fail = 'report_health { build:"a" checks { name:"reader" passed:false detail:"missing" } }'
        self.assertIn("CONFLICT", self.query(fail))
        wf, _ = self.lease()
        for _ in range(3):
            self.assertIn("receipt", self.query(fail, wf))
        self.assertIn("count: 1", self.query(read))
        self.assertNotIn("missing", self.query("read_incidents { game:POE2 }"))
        self.assertIn("missing", self.query("read_session { game:WARFRAME }"))
        self.stop()
        self.start()
        self.assertNotIn("health", self.query("read_session { game:WARFRAME }"))
        wf, _ = self.lease()
        self.assertIn("receipt", self.query('report_health { build:"b" checks { name:"reader" } }', wf))
        self.assertIn("missing", self.query(read))
        self.assertIn("receipt", self.query('report_health { build:"b" checks { name:"reader" passed:true } }', wf))
        self.assertNotIn("missing", self.query(read))


    def test_control_waits_for_reader_without_crossing_leases(self):
        requester = self.connect()
        op = "command {game:WARFRAME action:HUD_SHOW wait_for_reader:true}"
        requester.sendall(n.encode(op))
        self.assertFalse(select.select([requester], [], [], 0.1)[0])
        self.assertIn("BUSY", self.query(op))
        owner, lease = self.lease()
        listener = self.reader(lease)
        command = n.receive(listener)
        self.assertIn("HUD_SHOW", command)
        self.assertNotIn("wait_for_reader", command)
        self.assertIn("BUSY", self.query(op))
        ticket = re.search(r"ticket: (\d+)", command).group(1)
        self.assertIn("receipt", self.query(f"command_result {{ ticket:{ticket} applied:true }}", owner))
        self.assertIn("applied: true", n.receive(requester))
        requester.sendall(n.encode(op))
        self.assertFalse(select.select([requester], [], [], 0.1)[0])
        owner.close()
        self.assertIn("EXPIRED", n.receive(requester))
        _, lease = self.lease()
        fresh = self.reader(lease)
        self.assertFalse(select.select([fresh], [], [], 0.1)[0])
        self.assertIn("INVALID", self.query("command {game:WARFRAME action:REFRESH_STATUS wait_for_reader:true}"))

    def test_control_wait_retires_on_timeout_and_caller_disconnect(self):
        op = "command {game:WARFRAME action:OVERLAY_SHOW wait_for_reader:true}"
        with self.connect() as transient:
            transient.sendall(n.encode(op))
            self.assertFalse(select.select([transient], [], [], 0.1)[0])
        with self.connect() as requester:
            requester.settimeout(6)
            self.assertIn("EXPIRED", self.query(op, requester))
        _, lease = self.lease()
        fresh = self.reader(lease)
        self.assertFalse(select.select([fresh], [], [], 0.1)[0])


if __name__ == "__main__":
    unittest.main(argv=[__file__])
