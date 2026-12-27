# Forma planner

Find a set of slot polarities that fits all configurations of one item.
From Build Planner, open a saved group and compare its configurations.
The planner computes a proposal; it does not apply Forma in the game.

## Plan a saved group

Use `retinue warframe builds` to list groups and supply an ID to show its
current revision. Request that revision explicitly so a concurrent edit can't
silently change the input.

```bash
retinue warframe builds
retinue warframe builds "$group"
retinue warframe forma-plan --group "$group" --revision "$revision"
```

A calculation for a saved group uses the selected copy's current capacity,
unlocks and polarities when the inventory identifies that copy. Otherwise
it uses the saved baseline. Neither operation edits the group.

The group list shows a separate plan number when it has a stored result.
Use that number to read the calculation without contacting a catalog or
running the solver again:

```bash
retinue warframe forma-plan --group "$group" --revision "$revision" --stored "$stamp"
```

A different group revision, a changed target or a change to required catalog
data can make the result unavailable. List the group again before deciding
whether to recalculate. Omit `--stored` for a new calculation.

## Plan from a configuration

For an item you haven't saved in Build Planner, create a YAML file such as
`frame.yml`. List the starting polarities from left to right. A null slot
has no polarity. Give a mod a one-based slot number to keep it there,
or omit the slot to let the solver place it.

```yaml
item:
  name: Two Slot Frame
  type: warframe
  capacity: 30
  slots: [null, null]
builds:
  - name: Primary
    mods:
      - {name: First, polarity: V, cost: 16, slot: 1}
      - {name: Second, polarity: V, cost: 16}
    arcanes: [{name: Arcane Guardian, rank: 5}]
constraints: {max_forma: 1}
```

```bash
retinue warframe forma-plan --config frame.yml --visualize
retinue warframe visualize frame.yml
retinue warframe visualize frame.plan.yml --svg
```

The first command writes `frame.plan.yml` and `frame.plan.html`. The other two
render the starting layout and the saved result without a running daemon.
Use `--open` to launch the viewer. Old plan files without a starting board
show **Unknown**, not an empty polarity.

Put builds that must fit the same board together under `builds`. Repeat
`--config` for independent items. Use `--output FILE` to choose the plan
file, including for a saved group. The file contains one YAML document
per solved item. A partial batch returns a failure status but keeps the
successful results.

With `reactor: true` the planner doubles the base capacity. Use `aura_slot`
and `exilus_slot` for special polarities and `slot: aura` or `slot: exilus`
on their mods. Omit cost or polarity to use the mod catalog. Without an
explicit rank the catalog supplies the maximum-rank cost. Explicit costs
and polarities take precedence; a warning indicates a mismatch.

## Try a loadout

The file argument accepts JSON, or a single dash for standard input:

```bash
retinue --json warframe forma-plan - <<'JSON'
{
  "capacity": 5,
  "slots": [{"id":"a","role":"mod"}],
  "members": [
    {"id":"first","mods":[{"slot":"a","drain":9,"polarity":"madurai"}]}
  ]
}
JSON
```

One unpolarized slot cannot fit a drain of nine into five capacity. Matching
the polarity brings the cost down to five. The result has status `optimal`,
one change and a used capacity of five. Distinguish an infeasible plan from
a rejected input such as an unknown slot. See [solver details](developer/forma_plan.md)
or [calculate equipment metrics](build-stats.md).
