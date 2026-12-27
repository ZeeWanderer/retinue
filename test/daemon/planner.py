"""Black-box planning checks against a private service and controlled mod catalog."""
from itertools import permutations, product
import json
import re
import subprocess
import unittest

from feed import LocalFeed, ROOT
from foundry import attach
import notifications as n


class Planner(LocalFeed, n.Harness, unittest.TestCase):
    def plan(self, capacity, body):
        return self.query(f"plan_build {{ loadout {{ capacity:{capacity} {body} }} }}")

    def change(self, revision, kind, args=""):
        key = n.identity(100 + revision)
        answer = self.query(f'edit_build {{ mutation_id:"{key}" id:"g" revision:{revision} kind:{kind} {args} }}')
        self.assertIn(f"revision: {revision + 1}", answer)

    def preview_fields(self, reply, prefix):
        fields = {key: json.loads(value) for key, value in
                  re.findall(r'^\s*(baseline|member|fingerprint|member_id): (".*")$', reply, re.M)}
        member = json.loads(fields["member"])
        fingerprint = member["snapshot"]["fingerprint"]
        self.assertRegex(fingerprint, r"^[0-9a-f]{64}$")
        self.assertEqual(fields["member_id"], f"{prefix}:{fingerprint}")
        self.assertEqual(member["id"], fields["member_id"])
        if prefix.startswith("source:"):
            self.assertEqual(fields["fingerprint"], fingerprint)
        return fields

    @staticmethod
    def member_args(preview):
        return f'member:{json.dumps(preview["member_id"])} document:{json.dumps(preview["member"])}'

    def save_revisions(self, first, second):
        self.assertNotEqual(first["member_id"], second["member_id"])
        self.change(2, "PUT_MEMBER", self.member_args(first))
        self.change(3, "PUT_MEMBER", self.member_args(second))
        saved = self.query('read_builds { id:"g" }')
        doc = json.loads(json.loads(re.search(r'^\s*document: (".*")$', saved, re.M)[1]))
        self.assertCountEqual(doc["members"], [json.loads(first["member"]), json.loads(second["member"])])

    def test_build_import_is_a_preview_bound_to_content_and_target(self):
        build = self.overframe()
        build["description"] = "Keep elemental pairs together"
        result = self.query('read_dataset { dataset:"overframe" }')
        self.assertIn("Hunter's Rifle", result.replace("\\'", "'"))
        result = self.query('browse_builds { definition:"/rifle" title:"a&b" }')
        self.assertIn('author: "Name"', result)
        self.assertNotIn("member_id", result)
        self.assertFalse(any("/db/mods." in p for p in self.feed.requests))

        def preview():
            reply = self.query("preview_build { id:30 }")
            self.assertIn("source_builds", reply)
            return self.preview_fields(reply, "source:overframe:30")

        first = preview()
        record = json.loads(first["member"])
        self.assertEqual(record["snapshot"]["metadata"]["description"], build["description"])
        slots = record["snapshot"]["presentation"]["upgrades"]
        self.assertEqual([(s["topology_slot"], s["cost"]) for s in slots], [("mod-8", 6)])
        shape = record["snapshot"]["presentation"]["topology"]
        self.assertEqual(shape["layout_class"], "primary")
        regular = next(region for region in shape["regions"] if region["id"] == "mods")
        self.assertEqual([slot["player_index"] for slot in regular["slots"]], list(reversed(range(8))))
        self.assertFalse(any("unlocked" in slot for region in shape["regions"] for slot in region["slots"]))
        self.assertNotIn("groups {", self.query("read_builds {}"))
        build.update(title="Better title", score=7)
        build["slots"].reverse()
        self.assertEqual(first["member_id"], preview()["member_id"])
        build["slots"][0]["rank"] += 1
        second = preview()
        self.assertEqual(1, sum("/db/mods." in p for p in self.feed.requests))
        self.change(0, "CREATE", 'name:"G" definition:"/rifle"')
        baseline = dict(capacity=30, definition_id="/rifle", instance_id="i", **{"class": "primary"},
                        topology=dict(regions=[dict(slots=[
                            dict(id="mod-8", player_index=0, role="mod", planner=True)])]))
        self.change(1, "SET_BASELINE", "document:" + json.dumps(json.dumps(baseline)))
        self.save_revisions(first, second)
        plan = self.query('plan_build { saved { id:"g" revision:4 } }')
        self.assertIn("used: 6", plan)
        self.assertIn("used: 7", plan)

    def test_build_import_rejects_missing_or_ambiguous_evidence(self):
        build = self.overframe()
        for update in (dict(id=40), dict(item=11), dict(slots=[dict(slot_id=1, mod=1234, rank=4)]),
                       dict(slots=[dict(slot_id=1, mod=None)] * 2), dict(slots=[dict(slot_id=11, mod=None)])):
            self.feed.responses["/api/v1/builds/30/"] = (200, build | update)
            self.assertIn("PROVIDER", self.query("preview_build { id:30 }"))
        self.feed.responses["/api/v1/builds/30/"] = (200, build)
        build["slots"][1].update(mod=5, rank=8)
        result = self.query("preview_build { id:30 }")
        self.assertIn("Rifle Riven", result)
        self.change(0, "CREATE", 'name:"Other" definition:"/frame"')
        preview = self.preview_fields(result, "source:overframe:30")
        self.assertIn("INVALID", self.query(
            f'edit_build {{ mutation_id:"{n.identity(500)}" id:"g" revision:1 kind:PUT_MEMBER '
            f'{self.member_args(preview)} }}'))

    def test_build_import_never_follows_a_manifest_url(self):
        self.overframe()
        self.feed.responses["/_next/static/chunks/webpack.js"] = (
            200, b'<script src="https://invalid.example/_next/static/chunks/webpack-abcd1234.js">')
        self.assertIn("PROVIDER", self.query('read_dataset { dataset:"overframe" }'))
        self.assertFalse(any("/db/" in path for path in self.feed.requests))

    def test_instances_outlive_count_changes_but_not_equipment_replacement(self):
        game = self.connect()
        self.assertIn("game_lease", attach(game))
        def observe(body):
            game.sendall(n.encode("observe_stock {" + body + "}"))
            return n.receive(game)

        instances = 'read_dataset { dataset:"instances" }'
        self.assertIn("stock_receipt", observe("""
            sequence:1 baseline:1 more:true instances_observed:true equipment { item:"/item" owned:2 }
            instances { id:"x" item:"/item" collection:"Suits" name:"First" }
        """))
        self.assertIn("BUSY", self.query(instances))
        self.assertIn("published: true", observe("""
            sequence:1 part:1 baseline:1
            instances { id:"y" item:"/item" collection:"Suits" name:"Second" features:3
                        overrides { slot:7 value:"naramon" }
                        configs { name:"Main" abilities:"/ability" replaced_slot:0
                                  upgrades { slot:7 item:"/mod" rank:4 } } }
        """))
        listing = self.query(instances)
        self.assertIn("total: 2", listing)
        self.assertIn("Main", self.query('read_dataset { dataset:"configs" }'))
        self.assertFalse(self.feed.requests)
        epoch = listing.split("epoch: ")[1].splitlines()[0]
        rev = listing.split("revision: ")[1].splitlines()[0]
        mark = f'expected {{ epoch:{epoch} revision:{rev} }} instance:"y"'
        self.assertIn("published: true", observe('sequence:2 baseline:1 counts { item:"/blade" owned:1 }'))
        self.assertEqual(self.query(instances), listing)
        view = self.query("read_gear { " + mark + " }")
        self.assertIn('name: "Second"', view)
        self.assertIn("replaced_slot: 0", view)
        self.assertRegex(view, r'id: "mod-1"\s+position: 7\s+role: "mod"\s+polarity: "naramon"')
        self.assertNotIn("member_id:", view)
        self.assertFalse(self.feed.mod_requested.is_set())
        self.feed.mod_release.set()
        saved = self.query("read_gear { " + mark + " snapshot:0 }")
        preview = self.preview_fields(saved, "config:y:0")
        self.assertIn("Example Mod", saved)
        baseline = json.loads(preview["baseline"])
        snapshot = json.loads(preview["member"])["snapshot"]
        self.assertEqual(snapshot["config"]["ability_override"], {"Ability": "/ability", "Index": 0})
        presentation = snapshot["presentation"]
        self.assertEqual(presentation["topology"], baseline["topology"])
        self.assertEqual(presentation["effective_polarities"], baseline["effective_polarities"])
        self.assertTrue(presentation["topology"]["regions"][0]["slots"][1]["unlocked"])
        self.change(0, "CREATE", 'name:"Group" definition:"/item"')
        self.change(1, "SET_BASELINE", "document:" + json.dumps(preview["baseline"]))
        self.change(2, "PUT_MEMBER", self.member_args(preview))
        self.assertIn("published: true", observe(
            'sequence:3 baseline:3 instances_observed:true equipment { item:"/item" }'))
        self.assertIn("CONFLICT", self.query("read_gear { " + mark + " }"))
        self.assertIn("dataset_page", self.query(instances))
        self.assertNotIn("Second", self.query(instances))
        game.close()
        plan = self.query('plan_build { saved { id:"g" revision:3 } }')
        self.assertIn("OPTIMAL", plan)
        self.assertIn("capacity: 60", plan)
        self.assertIn('ability_override: "/ability"', plan)

    def test_player_config_revisions_follow_the_selected_loadout(self):
        self.feed.mod_release.set()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))

            def preview(sequence, *, xp=0, reverse=False, rank=4, slot=7, ability="/a", index=0, replaced=None):
                upgrades = [f'upgrades {{ slot:{slot} item:"/mod" rank:{rank} }}',
                            'upgrades { slot:2 item:"/other" rank:0 }']
                if reverse:
                    upgrades.reverse()
                replacement = "" if replaced is None else f"replaced_slot:{replaced}"
                self.assertIn("published: true", self.query(f'''observe_stock {{
                    sequence:{sequence} baseline:{sequence} instances_observed:true
                    equipment {{ item:"/item" owned:1 }}
                    instances {{ id:"y" item:"/item" collection:"Suits" xp:{xp}
                        configs {{ index:{index} name:"Main" abilities:"{ability}" {replacement}
                                  {" ".join(upgrades)} }} }}
                }}''', game))
                listing = self.query('read_dataset { dataset:"instances" }')
                cursor = re.search(r"cursor \{([^}]+)\}", listing)[1]
                reply = self.query(f'read_gear {{ expected {{{cursor}}} instance:"y" snapshot:{index} }}')
                return self.preview_fields(reply, f"config:y:{index}")

            first = preview(1)
            self.assertEqual(json.loads(first["member"])["snapshot"]["config"]["ability_override"], ["/a"])
            observed = preview(2, xp=123, reverse=True)
            self.assertEqual(json.loads(observed["member"])["snapshot"]["xp"], 123)
            self.assertEqual(first["member_id"], observed["member_id"])
            self.assertNotEqual(first["member_id"], preview(3, rank=5)["member_id"])
            self.assertNotEqual(first["member_id"], preview(4, slot=6)["member_id"])
            self.assertNotEqual(first["member_id"], preview(5, ability="/b")["member_id"])
            alternate = preview(6, index=1)
            self.assertNotEqual(json.loads(first["member"])["snapshot"]["fingerprint"],
                                json.loads(alternate["member"])["snapshot"]["fingerprint"])
            zero = preview(7, replaced=0)
            last = preview(8, replaced=3)
            self.assertNotEqual(zero["member_id"], last["member_id"])
            self.assertEqual(zero["baseline"], last["baseline"])

        self.change(0, "CREATE", 'name:"Group" definition:"/item"')
        self.change(1, "SET_BASELINE", "document:" + json.dumps(first["baseline"]))
        self.save_revisions(first, zero)

    def test_create_with_selected_configuration_is_atomic_and_replayable(self):
        base = dict(definition_id="/rifle", instance_id="copy", topology=dict(regions=[]))
        member = dict(id="config", kind="player_config", name="Default",
                      snapshot=dict(definition_id="/rifle", instance_id="copy", config=dict(upgrade_slots=[])))
        identity = n.identity(81)
        def create(loadout=member, baseline=base):
            encoded = json.dumps(json.dumps(loadout))
            initial = json.dumps(json.dumps(baseline))
            return self.query(f'edit_build {{ mutation_id:"{identity}" id:"g" kind:CREATE '
                              f'name:"Builds" definition:"/rifle" member:"config" document:{encoded} '
                              f'initial_baseline:{initial} }}')
        self.assertIn("INVALID", create(member | dict(id="other")))
        self.assertIn("INVALID", create(member | dict(snapshot=dict(definition_id="/other"))))
        self.assertIn("INVALID", create(baseline=base | dict(definition_id="/other")))
        self.assertNotIn("groups {", self.query("read_builds {}"))
        self.assertIn("revision: 1", create())
        self.assertIn("revision: 1", create())
        self.assertIn("REUSED_ID", create(baseline=base | dict(instance_id="different")))
        saved = self.query('read_builds { id:"g" }')
        doc = json.loads(json.loads(re.search(r'^\s*document: (".*")$', saved, re.M)[1]))
        self.assertEqual(doc["members"], [member])
        self.assertEqual(doc["baseline"], base)
        self.assertEqual(doc["revision"], 1)
        self.assertIn("INVALID", self.query(
            f'edit_build {{ mutation_id:"{n.identity(82)}" id:"g" revision:1 kind:RENAME '
            'name:"Replaced" initial_baseline:"{}" }'))

    def test_complete_snapshot_runs_offline_and_requires_the_exact_revision(self):
        self.change(0, "CREATE", 'name:"Group" definition:"Frame"')
        self.assertIn("INCOMPLETE", self.query('plan_build { saved { id:"g" revision:1 } }'))
        baseline = dict(capacity=4, definition_id="Frame", instance_id="x", features=dict(double_capacity=True),
                        topology=dict(regions=[dict(slots=[dict(id="a", player_index=7, role="mod", planner=True)])]))
        self.change(1, "SET_BASELINE", "document:" + json.dumps(json.dumps(baseline)))
        mod = dict(slot=7, base_drain=8, rank=1, polarity="madurai")
        member = dict(id="b", kind="player_config", snapshot=dict(config=dict(upgrade_slots=[mod])))
        self.change(2, "PUT_MEMBER", 'member:"b" document:' + json.dumps(json.dumps(member)))
        self.assertIn("CONFLICT", self.query('plan_build { saved { id:"g" revision:2 } }'))
        result = self.query('plan_build { saved { id:"g" revision:3 } }')
        for expected in ("revision: 3", "OPTIMAL", "cost: 1", "capacity: 8", "used: 5"):
            self.assertIn(expected, result)
        args = [n.client, "--socket", self.path, "--json", "warframe"]
        listing = json.loads(subprocess.check_output(args + ["builds"], timeout=3))
        self.assertNotIn("document", listing["groups"][0])
        group = json.loads(subprocess.check_output(args + ["builds", "g"], timeout=3))["groups"][0]
        self.assertEqual(group["revision"], 3)
        self.assertEqual(group["document"]["members"][0]["id"], "b")
        args += ["forma-plan", "--group", "g", "--revision"]
        plan = json.loads(subprocess.check_output(args + ["3"], timeout=3))
        self.assertEqual(plan["saved"], dict(id="g", revision=3))
        self.assertEqual(plan["cost"], 1)
        stale = subprocess.run(args + ["2"], capture_output=True, timeout=3)
        self.assertNotEqual(stale.returncode, 0)
        self.assertIn(b"revision changed", stale.stderr)
        self.assertEqual(self.feed.requests, [])

    def test_missing_cost_acquires_only_mods_and_an_edit_supersedes_a_running_plan(self):
        self.change(0, "CREATE", 'name:"Group" definition:"Frame"')
        slot = dict(id="a", role="mod", planner=True)
        baseline = dict(capacity=5, definition_id="Frame", instance_id="x", topology=dict(regions=[dict(slots=[slot])]))
        self.change(1, "SET_BASELINE", "document:" + json.dumps(json.dumps(baseline)))
        mod = dict(topology_slot="a", canonical_id="/mod", mod_polarity="madurai", rank=4)
        member = dict(id="m", kind="source_revision", snapshot=dict(presentation=dict(upgrades=[mod])))
        self.change(2, "PUT_MEMBER", 'member:"m" document:' + json.dumps(json.dumps(member)))
        inflight = self.connect()
        request = 'plan_build { saved { id:"g" revision:3 } }'
        inflight.sendall(n.encode(request))
        self.assertTrue(self.feed.mod_requested.wait(2))
        self.assertIn("BUSY", self.query(request))
        self.change(3, "RENAME", 'name:"After edit"')
        self.feed.mod_release.set()
        self.assertIn("CONFLICT", n.receive(inflight))
        result = self.query('plan_build { saved { id:"g" revision:4 } }')
        self.assertIn("revision: 4", result)
        self.assertIn("used: 5", result)
        self.assertIn("Example Mod", self.query('read_dataset { dataset:"mods" filter:"max_rank>=3" }'))
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)
        self.assertNotIn(ROOT + "Warframes.json", self.feed.requests)

    def test_special_slots_and_shared_build_constraints(self):
        spec = """
            slots { id:"a" role:"aura" polarity:"madurai" }
            slots { id:"b" role:"mod" }
            members { id:"first" mods { slot:"a" drain:5 polarity:"madurai" }
                                 mods { slot:"b" drain:22 polarity:"madurai" } }
            members { id:"second" mods { slot:"b" drain:10 polarity:"vazarin" } }
        """
        self.assertIn("IMPOSSIBLE", self.plan(5, spec))
        result = self.plan(5, spec + "allow_omni:true")
        self.assertIn("OPTIMAL", result)
        self.assertIn("cost: 4", result)
        self.assertIn("capacity: 15", result)
        self.assertIn("IMPOSSIBLE", self.plan(5, spec + "allow_omni:true max_cost:3"))
        self.assertIn("INVALID", self.plan(5, spec.replace('id:"b"', 'id:"a"')))

    def test_unlock_and_reuse_do_not_authorize_new_umbral_polarities(self):
        swap = """
            slots { id:"a" role:"mod" polarity:"umbral" }
            slots { id:"b" role:"mod" polarity:"madurai" }
            members { id:"m" mods { slot:"b" drain:10 polarity:"umbral" fixed:true } }
        """
        plan = self.plan(5, swap)
        self.assertIn("swap_with:", plan)
        self.assertNotIn("cost:", plan)
        self.assertIn("cost: 1", self.plan(5, swap + "needs_unlock:true"))
        locked = swap.replace('id:"a"', 'id:"a" swap_locked:true')
        self.assertIn("IMPOSSIBLE", self.plan(5, locked + "allow_omni:true"))
        self.assertIn("cost: 6", self.plan(5, locked + "allow_umbral:true"))

    def test_weapon_element_pairs_survive_slot_reassignment(self):
        spec = """
            slots { id:"a" role:"mod" polarity:"madurai" swap_locked:true }
            slots { id:"b" role:"mod" polarity:"zenurik" swap_locked:true }
            slots { id:"c" role:"mod" polarity:"vazarin" swap_locked:true }
            members { id:"m"
              mods { slot:"a" drain:10 polarity:"madurai" elements:"cold" }
              mods { slot:"b" drain:10 polarity:"vazarin" elements:"heat" }
              mods { slot:"c" drain:10 polarity:"zenurik" elements:"toxin" } }
            max_cost:0
        """
        self.assertIn("IMPOSSIBLE", self.plan(15, spec))
        self.assertIn("OPTIMAL", self.plan(15, spec.replace('elements:"toxin"', 'elements:"heat"')))

    def test_small_plans_against_exhaustive_enumeration(self):
        kinds = ("none", "madurai", "vazarin")
        mods = ((7, "madurai"), (9, "vazarin"), (6, "madurai"))
        def used(board):
            return min(sum(cost if s == "none" else (cost+1)//2 if s == pol else (cost*5+2)//4
                           for (cost, pol), s in zip(mods, slots)) for slots in permutations(board))
        targets = [(b, used(b)) for b in product(kinds, repeat=3)]
        for current in (("none",)*3, ("madurai", "vazarin", "none"), ("vazarin",)*3):
            slots = "".join(f'slots {{ id:"{i}" role:"mod" polarity:"{p}" }}' for i, p in enumerate(current))
            entries = "".join(f'mods {{ slot:"{i}" polarity:"{p}" drain:{d} }}' for i, (d, p) in enumerate(mods))
            for capacity in (10, 12, 15, 18, 24):
                best = min((sum(max(0, board.count(p)-current.count(p)) for p in kinds)
                            for board, amount in targets if amount <= capacity), default=None)
                result = self.plan(capacity, slots + 'members { id:"m" ' + entries + '}')
                if best is None:
                    self.assertIn("IMPOSSIBLE", result)
                else:
                    self.assertIn("OPTIMAL", result)
                    cost = re.search(r"cost: (\d+)", result)
                    self.assertEqual(int(cost[1]) if cost else 0, best)


    def forma_cli(self, *args, offline=False, ok=True):
        socket = self.root / "missing.sock" if offline else self.path
        result = subprocess.run([n.client, "--socket", socket, "--json", "warframe", *args],
                                capture_output=True, text=True, timeout=8)
        self.assertEqual(result.returncode, 0 if ok else 1, (result.stdout[:800], result.stderr))
        return json.loads(result.stdout) if result.stdout else result.stderr

    def test_authored_builds_and_independent_plans(self):
        from pathlib import Path
        fixtures = Path(__file__).resolve().parents[1] / "fixtures"
        self.feed.mod_release.set()
        self.feed.items["Mods.json"].append(dict(uniqueName="/gale", name="Gale Kick", polarity="madurai",
                                                  baseDrain=4, fusionLimit=3))
        cases = ["simple_capacity", "optional_slot", "unslotted_mods", "movable_aura", "omni_required",
                 "complex_dual_build", "complex_three_build", "mod_lookup_missing_fields",
                 "mod_lookup_preserve_cost", "mod_lookup_warn_mismatch"]
        args = [a for case in cases for a in ("--config", fixtures / (case + ".yml"))]
        output = self.root / "batch.plan.yml"
        doc = self.forma_cli("forma-plan", "--output", output, *args)
        rows = doc["results"]
        self.assertEqual([r["cost"] for r in rows[:7]], [1, 0, 1, 1, 4, 8, 7])
        self.assertEqual([r["builds"][0]["used"] for r in rows[7:]], [7, 5, 9])
        self.assertEqual({s["id"]: s["after"] for s in rows[0]["slots"]},
                         {"1": "none", "2": "madurai", "aura": "none", "exilus": "none"})
        mods = rows[2]["builds"][0]["assignments"]
        self.assertEqual({m["name"] for m in mods}, {"Madurai One", "Vazarin One"})
        self.assertTrue(all("source" not in m for m in mods))
        self.assertEqual({m["slot"] for m in mods}, {"1", "2"})
        self.assertTrue(any("swap_with" in action for action in rows[3]["operations"]))
        self.assertEqual(len(rows[6]["builds"]), 3)
        self.assertEqual([s["after"] for s in rows[6]["slots"]][-2:], ["omni", "naramon"])
        self.assertIn("cost", " ".join(rows[-1]["warnings"]))
        self.assertIn("polarity", " ".join(rows[-1]["warnings"]))
        self.assertEqual(len(output.read_text().split("\n---\n")), len(rows))
        self.assertEqual(self.forma_cli("visualize", output, offline=True)["documents"], len(rows))
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)

    def test_wisp_flexible_catalog_and_budget(self):
        from pathlib import Path
        fixture = Path(__file__).resolve().parents[1] / "fixtures/wisp.yml"
        self.feed.mod_release.set()
        mods = [("Growing Power", "madurai", -2, 5), ("Power Drift", "zenurik", 4, 5),
                ("Archon Intensify", "madurai", 6, 10), ("Primed Continuity", "madurai", 4, 10),
                ("Cataclysmic Gate", "zenurik", 6, 3), ("Adaptation", "vazarin", 2, 10),
                ("Augur Secrets", "naramon", 2, 5), ("Transient Fortitude", "madurai", 6, 10),
                ("Blind Rage", "madurai", 6, 10), ("Energy Conversion", "madurai", 10, 5),
                ("Archon Flow", "naramon", 6, 10), ("Archon Stretch", "naramon", 6, 10)]
        self.feed.items["Mods.json"] = [dict(uniqueName=f"/{i}", name=name, polarity=p, baseDrain=b, fusionLimit=r)
                                        for i, (name, p, b, r) in enumerate(mods)]
        out = self.root / "wisp.plan.yml"
        args = ["forma-plan", "--config", fixture, "--output", out]
        row = self.forma_cli(*args)["results"][0]
        self.assertEqual((row["cost"], len(row["builds"])), (2, 2))
        self.assertTrue(all(len(b["assignments"]) == 10 and b["used"] <= b["capacity"] for b in row["builds"]))
        before = out.read_bytes()
        limited = self.forma_cli(*args, "--max-forma", "1", ok=False)
        self.assertEqual(limited["results"][0]["status"], "impossible")
        self.assertEqual(out.read_bytes(), before)

    def test_visualize_originals_and_roundtrip_without_service(self):
        from pathlib import Path
        from xml.etree import ElementTree
        fixtures = Path(__file__).resolve().parents[1] / "fixtures"
        output = self.root / "original.svg"
        self.forma_cli("visualize", fixtures / "wisp.plan.expected.yml", "--svg", "--output", output, offline=True)
        labels = list(ElementTree.parse(output).getroot().itertext())
        for text in ("Cataclism Gate", "Flowers", "Archon Flow", "Energy Conversion", "Unknown", "2 Forma"):
            self.assertIn(text, labels)
        source = self.root / "name: with # marks.yml"
        source.write_text("""item: {name: "Mesa & Co", type: warframe, capacity: 10, reactor: true, slots: [V, null]}
builds:
  - name: "Build: ON #1"
    arcanes: [{name: Arcane Guardian, rank: 0}, Arcane Energize]
    ability_override: [Eclipse]
    mods:
      - {name: "Unplaced <script>", cost: 10, polarity: V}
      - {name: "Pinned", slot: 1, cost: 10, polarity: D}
""")
        self.forma_cli("visualize", source, offline=True)
        raw = source.with_suffix(".config.html").read_text()
        self.assertIn("Unplaced", raw)
        self.assertIn("Mesa &amp; Co", raw)
        self.assertNotIn("<script>", raw)
        self.feed.mod_release.set()
        doc = self.forma_cli("forma-plan", "--config", source, "--visualize")
        plan = source.with_suffix(".plan.yml")
        self.assertEqual(doc["output"], str(plan))
        self.assertEqual(doc["report"], str(plan.with_suffix(".html")))
        self.assertEqual(json.loads(plan.read_text())["config"], str(source))
        source.unlink()
        artifact = self.forma_cli("visualize", plan, offline=True)
        html = Path(artifact["report"]).read_text()
        for text in ("Build: ON #1", "Unplaced &lt;script&gt;", "Pinned", "Arcane Guardian (rank 0)",
                     "Arcane Energize", "Eclipse", "Empty", "/ 20 capacity"):
            self.assertIn(text, html)
        self.assertNotIn("<script>", html)
        self.assertNotIn(">Unplaced<", html)

    def test_reject_unusable_documents_and_catalog_ambiguity(self):
        from pathlib import Path
        fixtures = Path(__file__).resolve().parents[1] / "fixtures"
        output = self.root / "reject.yml"
        self.feed.mod_release.set()
        for i in range(2):
            self.feed.items["Mods.json"].append(dict(uniqueName=f"/{i}", name="Gale Kick", polarity="madurai",
                                                     baseDrain=4+i, fusionLimit=3))
        for file in ("invalid_config", "no_solution", "over_budget", "mod_lookup_missing_fields"):
            result = self.forma_cli("forma-plan", "--config", fixtures / (file + ".yml"), "--output", output, ok=False)
            if file.startswith("mod_lookup"):
                self.assertIn("Ambiguous", result["results"][0]["detail"])
            self.assertFalse(output.exists())
        for data in ("[", "a: 1\na: 2", "plan: &p [*p]", "item: [1]", "plan: []", ""):
            output.write_text(data)
            self.forma_cli("visualize", output, offline=True, ok=False)
            self.assertEqual(output.read_text(), data)
        output.write_bytes((fixtures / "simple_capacity.yml").read_bytes())
        self.forma_cli("visualize", output, "--output", output, offline=True, ok=False)
        self.assertEqual(output.read_bytes(), (fixtures / "simple_capacity.yml").read_bytes())


    def test_named_mod_via_mcp_without_local_paths(self):
        self.feed.mod_release.set()
        loadout = dict(capacity=5, slots=[dict(id="a", role="mod")],
                       members=[dict(id="test", mods=[dict(name="Example Mod", rank=3)])])
        calls = [dict(id=1, method="initialize",
                      params=dict(protocolVersion="2025-11-25", capabilities={}, clientInfo=dict(name="test", version="1"))),
                 dict(method="notifications/initialized"), dict(id=2, method="tools/list"),
                 dict(id=3, method="tools/call", params=dict(name="forma_plan", arguments=dict(loadout=loadout)))]
        with subprocess.Popen([n.client, "--socket", self.path, "mcp"], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, bufsize=0) as proc:
            for m in calls:
                proc.stdin.write(json.dumps(dict(jsonrpc="2.0", **m)).encode() + b"\n")
                if "id" not in m:
                    continue
                result = json.loads(n.line(proc.stdout))["result"]
                if m["id"] == 2:
                    schema = next(t["inputSchema"] for t in result["tools"] if t["name"] == "forma_plan")
                    spec = schema["properties"]["loadout"]["properties"]
                    member = spec["members"]["items"]["properties"]
                    self.assertIn({"required": ["name"]}, member["mods"]["items"]["anyOf"])
            proc.communicate(timeout=3)
        fit = json.loads(result["content"][0]["text"])["builds"][0]
        self.assertEqual(fit["used"], 5)
        self.assertEqual(fit["assignments"][0]["rank"], 3)
        self.assertNotIn("source", fit["assignments"][0])

    def test_snapshot_report_pins_labels_and_arcanes_without_network(self):
        self.change(0, "CREATE", 'name:"My saved build" definition:"Frame"')
        slots = [dict(id="main", role="mod", player_index=0, planner=True),
                 dict(id="empty", role="mod", player_index=1, planner=True),
                 dict(id="effect", role="arcane", player_index=2)]
        baseline = dict(definition_id="Frame", instance_id="x", capacity=30, topology=dict(regions=[dict(slots=slots)]))
        self.change(1, "SET_BASELINE", "document:" + json.dumps(json.dumps(baseline)))
        upgrades = [dict(slot=0, name="Vitality", polarity="vazarin", base_drain=2, rank=5),
                    dict(slot=2, name="Arcane Energize", rank=4)]
        member = dict(id="a", kind="player_config", name="A: Tank",
                      snapshot=dict(config=dict(upgrade_slots=upgrades, ability_override=["Roar"])))
        self.change(2, "PUT_MEMBER", 'member:"a" document:' + json.dumps(json.dumps(member)))
        out = self.root / "snapshot.plan.yml"
        response = self.forma_cli("forma-plan", "--group", "g", "--revision", "3", "--output", out)
        self.assertEqual(response["saved"], dict(id="g", revision=3))
        self.assertEqual(self.feed.requests, [])
        self.change(3, "RENAME", 'name:"Renamed"')
        self.forma_cli("visualize", out, offline=True)
        report = out.with_suffix(".html").read_text()
        for label in ("My saved build", "A: Tank", "Vitality (rank 5)", "Arcane Energize (rank 4)", "Empty", "Roar"):
            self.assertIn(label, report)
        self.assertNotIn("Renamed", report)
        self.assertIn("revision 3", report)


    def test_rectangular_matching_and_fixed_positions(self):
        kinds = ("none", "madurai", "vazarin")
        mods = [(9, "madurai"), (5, "madurai"), (8, "vazarin")]
        # One matching slot is reserved. Leave one of the other four empty, including
        # cases where a later mod must displace an earlier cheaper match.
        for board in product(kinds, repeat=4):
            def drain(cost, kind, slot):
                return cost if slot == "none" else (cost+1)//2 if slot == kind else (cost*5+2)//4
            best = min(sum(drain(c, k, board[i]) for (c, k), i in zip(mods, order))
                       for order in permutations(range(4), 3))
            slots = "".join(f'slots {{ id:"{i}" role:"mod" polarity:"{p}" }}' for i, p in enumerate(board))
            entries = "".join(f'mods {{ slot:"{i}" polarity:"{p}" drain:{d} }}' for i, (d, p) in enumerate(mods))
            spec = slots + 'slots { id:"fixed" role:"mod" polarity:"madurai" } members { id:"a" ' + entries
            spec += ' mods { slot:"fixed" polarity:"madurai" drain:10 fixed:true } }'
            result = self.plan(100, spec)
            self.assertIn(f"used: {best + 5}\n", result, board)


    def test_discovery_sorts_at_provider_and_checks_both_equipment_identifiers(self):
        build = self.overframe()
        listing = dict(id=30, item_data=dict(id=87), title="Build", score=2, formas=2,
                       created="2026-01-01T00:00:00Z", updated="2026-07-01T00:00:00Z")
        path = "/api/v1/builds/?item_id=87&limit=30&offset=30&sort_by="
        op = 'browse_builds { definition:"/rifle" offset:30 order:%s }'
        for order, value in (("SCORE", "Score"), ("UPDATED", "Updated"), ("LEAST_FORMA", "FormaAscending"),
                             ("MOST_FORMA", "FormaDescending"), ("NEWEST", "Created")):
            self.feed.responses[path + value] = (200, dict(count=31, results=[listing]))
            reply = self.query(op % order)
            self.assertIn('created: "2026-01-01T00:00:00Z"', reply)
            self.assertIn('updated: "2026-07-01T00:00:00Z"', reply)
            self.assertEqual(self.feed.requests[-1], path + value)
        for invalid in (dict(item=12), dict(item_data=dict(id=99)), dict(item_data={}), dict(item="87")):
            self.feed.responses[path + "Score"] = (200, dict(count=31, results=[listing | invalid]))
            self.assertIn("PROVIDER", self.query(op % "SCORE"))
        build["item_data"] = dict(id=88)
        self.assertIn("PROVIDER", self.query("preview_build { id:30 }"))


    def test_blank_copy_is_a_durable_baseline_not_a_synthetic_config(self):
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.assertIn("published: true", self.query("""observe_stock {
                sequence:1 baseline:1 instances_observed:true equipment { item:"/item" owned:2 }
                instances { id:"empty" item:"/item" collection:"Suits" name:"Spare" features:3
                            overrides { slot:7 value:"naramon" } }
                instances { id:"other" item:"/item" collection:"Suits" name:"Mirage" configs { name:"Main" } }
            }""", game))
            self.assertIn("total: 1", self.query('read_dataset { dataset:"configs" }'))
            listing = self.query('read_dataset { dataset:"equipment_choices" order:"instance" }')
            self.assertIn("total: 2", listing)
            self.assertIn("empty", listing)
            self.assertIn("Main", listing)
            self.assertNotIn("custom_name", listing)
            self.assertNotIn("Mirage", listing)
            labels = self.query('read_dataset { dataset:"equipment_choices" fields:"custom_name" }')
            self.assertIn("Spare", labels)
            self.assertIn("Mirage", labels)
            self.assertNotIn("Main", labels)
            mark = re.search(r"cursor \{([^}]+)\}", listing)[1]
            detail = self.query(f'read_gear {{ expected {{{mark}}} instance:"empty" }}')
            self.assertNotIn("member_id:", detail)
            initial = re.search(r'^\s*baseline: (".*")$', detail, re.M)[1]
            self.assertFalse(self.feed.mod_requested.is_set())
            self.change(0, "CREATE", 'name:"Group" definition:"/item"')
            self.change(1, "SET_BASELINE", "document:" + initial)
        self.stop()
        self.start()
        saved = self.query('read_builds { id:"g" }')
        doc = json.loads(json.loads(re.search(r'^\s*document: (".*")$', saved, re.M)[1]))
        self.assertEqual(doc["members"], [])
        base = doc["baseline"]
        self.assertEqual(base["instance_id"], "empty")
        self.assertEqual(base["capacity"], 30)
        self.assertTrue(base["features"]["double_capacity"])
        self.assertIn(("mod-1", "naramon"), [(p["slot_id"], p["polarity"]) for p in base["effective_polarities"]])


class OverframeAccounts(LocalFeed, n.Harness, unittest.TestCase):
    def start(self):
        import shutil
        from pathlib import Path

        stage = self.root / "private"
        binary = stage / "bin/retinue-daemon"
        helper = stage / "share/retinue/games/warframe/overframe"
        if not binary.exists():
            binary.parent.mkdir(parents=True)
            helper.mkdir(parents=True)
            shutil.copy2(n.daemon, binary)
            shutil.copyfile(Path(n.daemon).resolve().parents[1] / helper.relative_to(stage) / "window.py",
                            helper / "adapter.py")
            shutil.copyfile(Path(__file__).with_name("overframe_window.py"), helper / "window.py")
        self.server = n.start_daemon(self.root, binary=binary)

    def desktop(self):
        peer = self.connect()
        self.assertIn("desktop_lease", self.query("attach_desktop {}", peer))
        return peer

    def test_personal_sources_bind_identity_and_reject_public_fallback(self):
        build = self.overframe()
        listing = dict(id=30, item_data=dict(id=87), title="Favorite", score=2, formas=2,
                       author=dict(id=421, username="Builder"))
        base = "builds/?item_id=87&limit=30&offset=0&sort_by=Score"
        responses = {
            base + "&favorites=true": dict(count=1, results=[listing]),
            base + "&author_id=421": dict(count=1, results=[listing]),
            "builds/30/": build | dict(title="Private preview"),
        }
        def configure(account):
            (self.root / "fixture.json").write_text(json.dumps(dict(account=account, responses=responses)))

        configure(421)
        peer = self.desktop()
        login = "overframe_session { action:SIGN_IN }"
        status = "overframe_session {}"
        logout = "overframe_session { action:SIGN_OUT account:421 }"
        favorites = 'browse_builds { definition:"/rifle" scope:FAVORITES account:421 }'
        mine = favorites.replace("FAVORITES", "MINE")
        detail = "preview_build { id:30 account:421 }"
        self.assertIn("CONFLICT", self.query(login))
        self.assertIn("CONFLICT", self.query(favorites))
        self.assertIn("CONFLICT", self.query(detail))
        self.assertIn("INVALID", self.query(favorites.replace(" account:421", ""), peer))
        self.assertIn("INVALID", self.query(mine.replace("MINE", "EVERYONE"), peer))
        self.assertNotIn("account:", self.query(status, peer))
        self.assertIn("EXPIRED", self.query(favorites, peer))
        self.assertIn('name: "Sample"', self.query(login, peer))
        self.assertIn("account: 421", self.query(status, peer))
        self.assertIn("Favorite", self.query(favorites, peer))
        self.assertIn("Favorite", self.query(mine, peer))
        self.assertIn("Private preview", self.query(detail, peer))
        self.assertIn("EXPIRED", self.query(logout.replace("421", "11"), peer))
        self.assertIn("account: 421", self.query(status, peer))
        listing["author"]["id"] = 99
        configure(421)
        self.assertIn("PROVIDER", self.query(mine, peer))
        self.assertIn("Favorite", self.query(favorites, peer))
        configure(99)
        self.assertIn("EXPIRED", self.query(favorites, peer))
        self.assertNotIn("account:", self.query(status, peer))
        self.assertFalse(any(p.startswith("/api/v1/builds/") for p in self.feed.requests))
        self.assertIn("account: 99", self.query(login, peer))
        self.assertNotIn("account:", self.query(logout.replace("421", "99"), peer))
        self.assertFalse((self.root / "overframe-web").exists())
        self.assertIn("source_builds", self.query('browse_builds { definition:"/rifle" title:"a&b" }'))

    def test_cancel_login_releases_the_browser_without_publishing(self):
        import time
        path = self.root / "fixture.json"
        path.write_text('{"hold":true}')
        with self.desktop() as peer:
            peer.sendall(n.encode("overframe_session {action:SIGN_IN}"))
            deadline = time.monotonic() + 4
            while not (self.root / "opened").exists():
                self.assertLess(time.monotonic(), deadline)
                time.sleep(.01)
            self.assertIn("BUSY", self.query("overframe_session {}", self.desktop()))
            self.assertIn("builds", self.query("read_builds {}"))
        peer = self.desktop()
        while True:
            status = self.query("overframe_session {}", peer)
            if "BUSY" not in status:
                break
            self.assertLess(time.monotonic(), deadline)
        self.assertIn("overframe_profile", status)
        self.assertNotIn("account:", status)


    def test_webkit_persistence_and_identity_change_during_read(self):
        # Optional: run service-planner under xvfb-run with RETINUE_TEST_WEBKIT=1.
        import http.server
        import os
        import threading
        if os.getenv("RETINUE_TEST_WEBKIT") != "1":
            self.skipTest("requires GTK 4, WebKitGTK 6 and a private display")

        class Site(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                self.send_response(200)
                if self.path == "/account/":
                    self.send_header("Content-Type", "text/html")
                    self.send_header("Set-Cookie", "demo=1; Path=/; Max-Age=90; HttpOnly")
                    data = b"<!doctype html>"
                else:
                    self.send_header("Content-Type", "application/json")
                    if self.path == "/api/v1/auth-info/":
                        user = None
                        if self.headers.get("Cookie") == "demo=1":
                            user = dict(id=self.server.identity, username="Sample", email="not-for-ipc")
                        data = json.dumps(dict(user=user)).encode()
                    else:
                        if "author_id=" in self.path:
                            self.server.identity += 1
                        data = b'{"count":0,"results":[]}'
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
        site.identity = 421
        threading.Thread(target=site.serve_forever, args=(0.02,), daemon=True).start()
        self.addCleanup(site.server_close)
        self.addCleanup(site.shutdown)
        self.overframe()
        (self.root / "fixture.json").write_text(json.dumps({"webkit": site.server_port}))
        peer = self.desktop()
        peer.settimeout(16)
        login = "overframe_session { action:SIGN_IN }"
        reply = self.query(login, peer)
        self.assertIn("account: 421", reply)
        self.assertNotIn("not-for-ipc", reply)
        self.assertIn("account: 421", self.query("overframe_session {}", peer))
        favorites = 'browse_builds { definition:"/rifle" scope:FAVORITES account:421 }'
        self.assertIn("source_builds", self.query(favorites, peer))
        self.assertIn("EXPIRED", self.query(favorites.replace("FAVORITES", "MINE"), peer))
        self.assertNotIn("account:", self.query("overframe_session {}", peer))
        self.assertIn("account: 422", self.query(login, peer))
        self.assertIn("overframe_profile", self.query("overframe_session {action:SIGN_OUT account:422}", peer))
        self.assertFalse((self.root / "overframe-web").exists())


    def test_account_wide_pages_resolve_each_item_and_never_fall_back_to_public(self):
        self.overframe(mixed=True)
        first = dict(id=30, item_data=dict(id=87), title="One", score=2, formas=2, author=dict(id=421, username="Owner"))
        second = dict(first, id=31, item_data=dict(id=88), title="Two")
        base = "builds/?limit=30&offset=0&sort_by=Score"
        rows = dict(count=2, results=[first, second])
        def configure():
            responses = {base + "&author_id=421": rows, base + "&favorites=true": rows,
                         base.replace("?", "?item_id=87&") + "&favorites=true": rows}
            (self.root / "fixture.json").write_text(json.dumps(dict(account=421, responses=responses)))

        configure()
        peer = self.desktop()
        mine = 'browse_builds { scope:MINE account:421 }'
        favorites = mine.replace("MINE", "FAVORITES")
        self.assertIn("INVALID", self.query('browse_builds {}', peer))
        self.assertIn("INVALID", self.query('browse_builds { scope:MINE }', peer))
        self.assertIn("CONFLICT", self.query(mine))
        self.assertIn("EXPIRED", self.query(mine, peer))
        self.assertIn("account: 421", self.query("overframe_session {action:SIGN_IN}", peer))
        for query in (mine, favorites):
            reply = self.query(query, peer)
            self.assertIn('definition: "/rifle"', reply)
            self.assertIn('definition: "/pistol"', reply)
        self.assertIn("PROVIDER", self.query('browse_builds { definition:"/rifle" scope:FAVORITES account:421 }', peer))
        second["author"] = dict(id=42, username="Another")
        configure()
        self.assertIn("PROVIDER", self.query(mine, peer))
        self.assertIn("Two", self.query(favorites, peer))
        self.assertFalse(any(path.startswith("/api/v1/builds/") for path in self.feed.requests))


class GroupDirectory(n.Harness, unittest.TestCase):
    @staticmethod
    def edition(page):
        return re.search(r"cursor \{\s+epoch: (\d+)\s+revision: (\d+)\s+\}", page).groups()

    def test_committed_groups_wake_other_windows_once_and_recover_after_replacement(self):
        import select
        observer, writer = self.connect(), self.connect()
        page = self.query("read_builds {}", observer)
        epoch, revision = self.edition(page)

        def wait():
            return f"read_builds {{ applied {{ epoch:{epoch} revision:{revision} }} }}"

        def edit(seq, kind, args=""):
            return (f'edit_build {{ mutation_id:"{n.identity(800 + seq)}" id:"g" '
                    f'revision:{seq} kind:{kind} {args} }}')

        create = edit(0, "CREATE", 'name:"First" definition:"/rifle"')
        member = json.dumps(dict(id="one", name="Primary", snapshot=dict(rank=1)))
        for i, op in enumerate([create, edit(1, "PUT_MEMBER", 'member:"one" document:' + json.dumps(member)),
                                edit(2, "OPTIONS", 'document:"{}"'), edit(3, "DELETE_GROUP")]):
            observer.sendall(n.encode(wait()))
            if i == 1:
                self.assertIn("revision: 1", self.query(create, writer))
                self.assertIn("CONFLICT", self.query(edit(7, "RENAME", 'name:"Lost"'), writer))
                self.assertEqual(self.edition(self.query("read_builds {}", writer)), (epoch, revision))
                self.assertFalse(select.select([observer], [], [], 0)[0])
            self.assertIn("build_receipt", self.query(op, writer))
            page = n.receive(observer)
            self.assertEqual(self.edition(page), (epoch, str(int(revision) + 1)))
            epoch, revision = self.edition(page)
            self.assertEqual('name: "First"' in page, i != 3)
            if i in (1, 2):
                self.assertIn("members: 1", page)
                detail = self.query('read_builds { id:"g" }', self.connect())
                self.assertIn("Primary", detail)
                self.assertEqual(self.edition(detail), (epoch, revision))

        observer.close()
        writer.close()
        self.stop()
        self.start()
        fresh = self.query(wait())
        self.assertNotIn("groups {", fresh)
        self.assertNotEqual(epoch, self.edition(fresh)[0])

    def test_saved_group_continuations_cannot_cross_a_commit(self):
        import sqlite3
        self.stop()
        with sqlite3.connect(self.db) as db:
            for i in range(130):
                key = f"g{i:03d}"
                doc = dict(id=key, revision=1, name=key, definition_id="/rifle", members=[])
                db.execute("INSERT INTO build_group(id,revision,document) VALUES(?,1,?)", (key, json.dumps(doc)))
        db.close()
        self.start()
        def cli(*args):
            return subprocess.run([n.client, "--socket", self.path, "warframe", "builds", *args],
                                  text=True, capture_output=True, timeout=5)
        page = cli()
        self.assertEqual(page.returncode, 0, page.stderr)
        after = re.search(r"Next: --after (\S+)", page.stdout)[1]
        tail = cli("--after", after)
        self.assertEqual(tail.returncode, 0, tail.stderr)
        self.assertIn("g129", tail.stdout)
        self.assertNotIn("g127", tail.stdout)
        change = f'edit_build {{ mutation_id:"{n.identity(901)}" id:"g001" revision:1 kind:DELETE_GROUP }}'
        self.assertIn("build_receipt", self.query(change))
        self.assertNotEqual(cli("--after", after).returncode, 0)
        self.assertIn("CONFLICT", self.query(f'read_builds {{ after:"{after}" }}'))
        self.assertIn("INVALID", self.query('read_builds { id:"g129" applied { epoch:2 revision:1 } }'))


class PlanFixture(LocalFeed, n.Harness):
    rejected = r"\b(?:EXPIRED|CONFLICT)\b"

    def restart(self):
        import os
        from unittest.mock import patch

        self.stop()
        with patch.dict(os.environ, RETINUE_WARFRAME_FEED=f"http://127.0.0.1:{self.feed.server_port}",
                        RETINUE_ASSET_FEED=f"http://127.0.0.1:{self.feed.server_port}", NO_PROXY="127.0.0.1"):
            self.start()

    def create(self, group="g", *, catalog=False):
        slot = dict(id="mod-1", player_index=7, role="mod", planner=True)
        baseline = dict(definition_id="/item", instance_id="copy", capacity=8,
                        topology=dict(regions=[dict(slots=[slot])]))
        mod = dict(slot=7, item_type="/mod", rank=4, polarity="madurai")
        if not catalog:
            mod["base_drain"] = 6
        member = dict(id="m", kind="player_config", snapshot=dict(
            definition_id="/item", instance_id="copy", config=dict(upgrade_slots=[mod])))
        request = (f'edit_build {{ mutation_id:"{n.identity(ord(group))}" id:"{group}" kind:CREATE '
                   f'name:"Group" definition:"/item" member:"m" document:{json.dumps(json.dumps(member))} '
                   f'initial_baseline:{json.dumps(json.dumps(baseline))} }}')
        self.assertIn("revision: 1", self.query(request))
        return request

    @staticmethod
    def stamp(reply):
        match = re.search(r"^\s*plan_stamp: (\d+)$", reply, re.M)
        return int(match[1]) if match else 0

    def solve(self, peer=None, *, revision=1, basis="SNAPSHOT"):
        result = self.query(f'plan_build {{ saved {{ id:"g" revision:{revision} }} }}', peer)
        self.assertRegex(result, rf'saved \{{\s+id: "g"\s+revision: {revision}\s+\}}')
        self.assertIn("status: OPTIMAL", result)
        self.assertIn("basis: " + basis, result)
        if basis == "SNAPSHOT":
            self.assertNotIn("target:", result)
            self.assertIn("capacity: 8", result)
        return result

    def stored(self, stamp, peer=None, *, revision=1, group="g"):
        return self.query(f'plan_build {{ stored {{ group {{ id:"{group}" revision:{revision} }} '
                          f'stamp:{stamp} }} }}', peer)

    def check_group(self, page, revision, stamp, group="g"):
        self.assertRegex(page, rf'groups \{{\s+id: "{group}"\s+revision: {revision}\b')
        self.assertEqual(self.stamp(page), stamp, page)

    @staticmethod
    def watch(peer, page):
        epoch, revision = GroupDirectory.edition(page)
        peer.sendall(n.encode(f"read_builds {{ applied {{ epoch:{epoch} revision:{revision} }} }}"))

    def changed(self, peer, previous):
        page = n.receive(peer)
        self.assertIn("builds {", page)
        epoch, revision = GroupDirectory.edition(previous)
        self.assertEqual(GroupDirectory.edition(page), (epoch, str(int(revision) + 1)))
        return page


class StoredPlans(PlanFixture, unittest.TestCase):
    def test_standalone_plan_does_not_publish_a_saved_result(self):
        self.create()
        page = self.query("read_builds {}")
        self.check_group(page, 1, 0)
        result = self.query('''plan_build { loadout {
            capacity:8 slots { id:"mod-1" role:"mod" }
            members { id:"m" mods { slot:"mod-1" drain:10 polarity:"madurai" } }
        } }''')
        self.assertIn("status: OPTIMAL", result)
        # AUTHORED is the implicit proto3 default.
        self.assertNotRegex(result, r"\b(saved \{|basis:|target:|plan_stamp:)")
        self.assertEqual(self.query("read_builds {}"), page)
        self.assertEqual(self.feed.requests, [])

    def test_peer_publication_reopen_restart_edit_and_delete(self):
        import select

        create = self.create()
        writer, reader = self.connect(), self.connect()
        page = self.query("read_builds {}", reader)
        self.check_group(page, 1, 0)
        self.watch(reader, page)
        plan = self.solve(writer)
        stamp = self.stamp(plan)
        self.assertGreater(stamp, 0)
        page = self.changed(reader, page)
        self.check_group(page, 1, stamp)
        self.assertNotIn("document:", page)
        self.assertEqual(self.stored(stamp, reader), plan)
        reader.close()
        with self.connect() as reopened:
            detail = self.query('read_builds { id:"g" }', reopened)
            self.check_group(detail, 1, stamp)
            self.assertEqual(self.stored(stamp, reopened), plan)
        writer.close()
        self.restart()

        reader, writer = self.connect(), self.connect()
        self.watch(reader, page)
        fresh = n.receive(reader)
        self.assertNotEqual(GroupDirectory.edition(fresh)[0], GroupDirectory.edition(page)[0])
        self.check_group(fresh, 1, stamp)
        self.assertEqual(self.stored(stamp, writer), plan)
        self.watch(reader, fresh)
        self.assertRegex(self.stored(1 if stamp != 1 else 2, writer), self.rejected)
        self.assertIn("revision: 1", self.query(create, writer))
        self.assertEqual(self.solve(writer), plan)
        self.assertEqual(self.query("read_builds {}", writer), fresh)
        self.assertFalse(select.select([reader], [], [], 0)[0])

        rename = f'edit_build {{ mutation_id:"{n.identity(2)}" id:"g" revision:1 kind:RENAME name:"Peer" }}'
        self.assertIn("revision: 2", self.query(rename, writer))
        edited = self.changed(reader, fresh)
        self.check_group(edited, 2, 0)
        self.assertRegex(self.stored(stamp, reader), self.rejected)
        self.watch(writer, edited)
        updated = self.solve(reader, revision=2)
        next_stamp = self.stamp(updated)
        page = self.changed(writer, edited)
        self.check_group(page, 2, next_stamp)
        self.assertEqual(self.stored(next_stamp, writer, revision=2), updated)
        self.assertRegex(self.stored(next_stamp, writer, revision=1), self.rejected)
        self.watch(writer, page)
        delete = f'edit_build {{ mutation_id:"{n.identity(3)}" id:"g" revision:2 kind:DELETE_GROUP }}'
        self.assertIn("build_receipt", self.query(delete, reader))
        self.assertNotIn("groups {", self.changed(writer, page))
        self.assertRegex(self.stored(next_stamp, writer, revision=2), self.rejected)
        self.assertEqual(self.feed.requests, [])

    def test_stored_reads_bypass_busy_solver_and_edit_supersedes_pending_publication(self):
        self.create()
        plan = self.solve()
        stamp = self.stamp(plan)
        self.create("h", catalog=True)
        self.assertIn("INVALID", self.stored(0))
        self.assertIn("INVALID", self.stored(stamp, revision=0))
        self.assertRegex(self.stored(stamp, group="h"), self.rejected)
        self.assertEqual(self.feed.requests, [])

        inflight, peer = self.connect(), self.connect()
        inflight.sendall(n.encode('plan_build { saved { id:"h" revision:1 } }'))
        self.assertTrue(self.feed.mod_requested.wait(2))
        try:
            self.assertEqual(self.stored(stamp, peer), plan)
            edit = f'edit_build {{ mutation_id:"{n.identity(2)}" id:"h" revision:1 kind:RENAME name:"New" }}'
            self.assertIn("revision: 2", self.query(edit, peer))
            edited = self.query("read_builds {}", peer)
        finally:
            self.feed.mod_release.set()
        self.assertRegex(n.receive(inflight), self.rejected)
        self.assertEqual(self.query("read_builds {}", peer), edited)
        self.check_group(self.query('read_builds { id:"h" }', peer), 2, 0, group="h")
        self.assertEqual(self.stored(stamp, peer), plan)
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)

    def observe(self, game, sequence, *, instance="copy", features=3, polarity="madurai", name="Main", mod=None):
        config = f'configs {{ name:"Main" upgrades {{ slot:{mod} item:"/mod" rank:4 }} }}' if mod is not None else ""
        copy = (f'instances {{ id:"{instance}" item:"/item" collection:"Suits" name:"{name}" '
                f'features:{features} overrides {{ slot:7 value:"{polarity}" }} {config} }}') if instance else ""
        reply = self.query(f'''observe_stock {{
            sequence:{sequence} baseline:{sequence} profile {{name:"Pilot"}} instances_observed:true
            equipment {{item:"/item" owned:{int(bool(instance))}}} {copy}
        }}''', game)
        self.assertIn("published: true", reply)

    @staticmethod
    def document(reply, field):
        encoded = re.search(rf'^\s*{field}: (".*")$', reply, re.M)[1]
        return json.loads(json.loads(encoded))

    def projected(self):
        instances = self.query('read_dataset { dataset:"instances" }')
        cursor = re.search(r"cursor \{([^}]+)\}", instances)[1]
        gear = self.query(f'read_gear {{ expected {{{cursor}}} instance:"copy" }}')
        return self.document(gear, "baseline")

    def test_owned_plan_survives_unrelated_inventory_and_cold_restore(self):
        self.create()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.observe(game, 1)
            current = self.projected()
            requests = self.feed.requests.copy()
            plan = self.solve(basis="OWNED")
            stamp = self.stamp(plan)
            self.assertEqual(self.document(plan, "target"), current)
            self.assertIn("capacity: 60", plan)
            self.assertRegex(plan, r'id: "mod-1"\s+before: "madurai"')
            page = self.query("read_builds {}")
            self.check_group(page, 1, stamp)
            detail = self.query('read_builds { id:"g" }')
            self.assertEqual(self.document(detail, "document")["baseline"]["capacity"], 8)
            self.assertIn("published: true", self.query(
                'observe_stock { sequence:2 baseline:1 counts { item:"/blade" owned:5 } }', game))
            self.assertEqual(self.stored(stamp), plan)
            self.observe(game, 3, name="Renamed", mod=7)
            self.assertEqual(self.projected(), current)
            self.assertEqual(self.stored(stamp), plan)
            self.assertEqual(self.query("read_builds {}"), page)

        self.assertEqual(self.stored(stamp), plan)
        self.restart()
        # Neither a gear lookup nor an explicit solve should be needed to restore authority.
        self.assertEqual(self.stored(stamp), plan)
        self.check_group(self.query("read_builds {}"), 1, stamp)
        self.assertEqual(self.projected(), current)
        self.assertEqual(self.feed.requests, requests)

    def test_ownership_gap_cannot_demote_verified_plan_and_new_unlock_does_retire_it(self):
        self.create()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.observe(game, 1)
            plan = self.solve(basis="OWNED")
        stamp = self.stamp(plan)
        self.restart()
        with self.connect() as game:
            self.assertIn("game_lease", attach(game))
            self.assertRegex(self.stored(stamp), self.rejected)
            self.assertIn("BUSY", self.query('plan_build { saved { id:"g" revision:1 } }'))
            self.check_group(self.query("read_builds {}"), 1, stamp)
            self.observe(game, 1, mod=7)
            self.assertEqual(self.stored(stamp), plan)
            self.observe(game, 2, mod=10)
            self.assertRegex(self.stored(stamp), self.rejected)
            self.check_group(self.query("read_builds {}"), 1, 0)

    def test_owned_change_republishes_same_revision_and_absence_only_allows_snapshot(self):
        self.create()
        game, peer = self.connect(), self.connect()
        self.assertIn("game_lease", attach(game))
        self.observe(game, 1)
        self.projected()
        requests = self.feed.requests.copy()
        first = self.stamp(self.solve(basis="OWNED"))
        page = self.query("read_builds {}", peer)
        self.check_group(page, 1, first)
        self.watch(peer, page)
        self.observe(game, 2, features=2, polarity="naramon")
        self.assertRegex(self.stored(first), self.rejected)
        cleared = self.changed(peer, page)
        self.check_group(cleared, 1, 0)
        self.watch(peer, cleared)
        changed = self.solve(basis="OWNED")
        second = self.stamp(changed)
        self.assertNotEqual(second, first)
        self.assertIn("capacity: 30", changed)
        self.assertRegex(changed, r'id: "mod-1"\s+before: "naramon"')
        self.assertEqual(self.document(changed, "target"), self.projected())
        page = self.changed(peer, cleared)
        self.check_group(page, 1, second)
        self.assertEqual(self.stored(second, peer), changed)
        self.assertRegex(self.stored(first, peer), self.rejected)

        self.watch(peer, page)
        self.observe(game, 3, instance=None)
        self.assertRegex(self.stored(second), self.rejected)
        self.check_group(self.changed(peer, page), 1, 0)
        snapshot = self.solve(peer)
        self.assertIn("used: 5", snapshot)
        self.assertRegex(self.stored(second, peer), self.rejected)
        if stamp := self.stamp(snapshot):
            self.assertEqual(self.stored(stamp, peer), snapshot)
        self.assertEqual(self.feed.requests, requests)

    def test_copy_replaced_during_mod_lookup_cannot_publish_a_stale_owned_plan(self):
        self.create(catalog=True)
        game, inflight = self.connect(), self.connect()
        self.assertIn("game_lease", attach(game))
        self.observe(game, 1)
        self.projected()
        page = self.query("read_builds {}")
        self.check_group(page, 1, 0)
        inflight.sendall(n.encode('plan_build { saved { id:"g" revision:1 } }'))
        self.assertTrue(self.feed.mod_requested.wait(2))
        try:
            # Identical definition and slot facts, but no longer the saved copy.
            self.observe(game, 2, instance="another")
        finally:
            self.feed.mod_release.set()
        reply = n.receive(inflight)
        if "forma_plan {" in reply:
            self.assertEqual(self.stamp(reply), 0, reply)
        else:
            self.assertRegex(reply, self.rejected)
        self.assertEqual(self.query("read_builds {}"), page)
        self.assertIn("used: 5", self.solve())
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)

    def test_missing_partition_suspends_a_plan_without_destroying_it(self):
        self.feed.mod_release.set()
        self.create(catalog=True)
        self.assertRegex(self.stored(1), self.rejected)
        plan = self.solve()
        stamp = self.stamp(plan)
        self.assertEqual(stamp, 1)
        self.assertEqual(self.stored(stamp), plan)
        refresh = "refresh_knowledge { source:KNOWLEDGE_COMMUNITY }"
        mods = self.feed.items.pop("Mods.json")
        self.assertIn("KNOWLEDGE_COMMUNITY", self.query(refresh))
        self.assertRegex(self.stored(stamp), self.rejected)
        self.check_group(self.query("read_builds {}"), 1, stamp)
        self.restart()
        self.assertRegex(self.stored(stamp), self.rejected)
        self.feed.items["Mods.json"] = mods
        self.assertIn("KNOWLEDGE_COMMUNITY", self.query(refresh))
        self.assertEqual(self.stored(stamp), plan)
        self.assertEqual(self.feed.requests.count(ROOT + "Mods.json"), 1)

    def test_catalog_identity_tracks_consumed_content_not_release_name(self):
        from feed import METADATA

        self.feed.mod_release.set()
        self.create(catalog=True)
        plan = self.solve()
        stamp = self.stamp(plan)
        self.assertIn("used: 5", plan)
        requests = [*METADATA, ROOT + "Mods.json"]
        self.assertEqual(self.feed.requests, requests)
        self.restart()
        self.assertEqual(self.stored(stamp), plan)
        peer = self.connect()
        page = self.query("read_builds {}", peer)
        self.check_group(page, 1, stamp)
        self.assertEqual(self.feed.requests, requests)
        refresh = "refresh_knowledge { source:KNOWLEDGE_COMMUNITY }"
        self.watch(peer, page)
        self.feed.items["Components.json"][0]["name"] = "Updated Blade"
        self.assertIn("KNOWLEDGE_COMMUNITY", self.query(refresh))
        self.assertEqual(self.stored(stamp), plan)
        self.assertEqual(self.query("read_builds {}"), page)
        self.assertEqual(self.feed.requests, requests + METADATA)
        self.feed.items["Mods.json"][0]["baseDrain"] = 8
        self.assertIn("KNOWLEDGE_COMMUNITY", self.query(refresh))
        self.assertRegex(self.stored(stamp), self.rejected)
        self.check_group(self.changed(peer, page), 1, 0)
        self.assertEqual(self.feed.requests, requests + METADATA * 2)
        updated = self.solve()
        self.assertIn("used: 6", updated)
        self.assertNotEqual(self.stamp(updated), stamp)
        self.assertEqual(self.stored(self.stamp(updated), peer), updated)
        self.assertEqual(self.feed.requests, requests + METADATA * 2 + [ROOT + "Mods.json"])


    def test_legacy_group_upgrade_exact_cli_read_and_damaged_result_recovery(self):
        import sqlite3

        self.create()
        self.stop()
        db = sqlite3.connect(self.db)
        try:
            with db:
                db.executescript("DROP TABLE build_plan; PRAGMA user_version=7;")
            subprocess.run([n.daemon, "--check", self.root], check=True, timeout=3, capture_output=True)
            self.assertEqual(db.execute("PRAGMA user_version").fetchone(), (7,))
        finally:
            db.close()
        self.restart()
        self.check_group(self.query("read_builds {}"), 1, 0)
        args = [n.client, "--socket", self.path, "--json", "warframe"]
        cmd = [*args, "forma-plan", "--group", "g", "--revision", "1"]
        plan = json.loads(subprocess.check_output(cmd, timeout=3))
        stamp = plan["plan_stamp"]
        self.assertGreater(stamp, 0)
        self.assertEqual(plan["basis"], "snapshot")
        group = json.loads(subprocess.check_output([*args, "builds", "g"], timeout=3))["groups"][0]
        self.assertEqual(group["plan_stamp"], stamp)
        read = [*cmd, "--stored", str(stamp)]
        self.assertEqual(json.loads(subprocess.check_output(read, timeout=3)), plan)
        for invalid in ([*cmd, "--stored", "0"], [*cmd, "--stored", str(stamp + 1)],
                        [*args, "forma-plan", "--stored", str(stamp)]):
            self.assertNotEqual(subprocess.run(invalid, timeout=3, capture_output=True).returncode, 0)

        self.stop()
        db = sqlite3.connect(self.db)
        try:
            with db:
                db.execute("UPDATE build_plan SET result=X'01' WHERE id='g'")
        finally:
            db.close()
        self.restart()
        self.assertNotEqual(subprocess.run(read, timeout=3, capture_output=True).returncode, 0)
        self.check_group(self.query("read_builds {}"), 1, 0)
        after = json.loads(subprocess.check_output([*args, "builds", "g"], timeout=3))["groups"][0]
        self.assertEqual(after["document"], group["document"])
        self.assertGreater(self.stamp(self.solve()), stamp)
        self.assertEqual(self.feed.requests, [])


if __name__ == "__main__":
    unittest.main(argv=[__file__])
