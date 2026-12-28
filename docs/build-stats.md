# Build statistics

Use the exact item name, definition path or owned instance ID. A name ignores
case but must identify one copy. The daemon uses the saved inventory after the
game exits. A new game session needs its own observation.

```bash
retinue warframe build-stats "Vasto Prime"
retinue warframe build-stats "Vasto Prime" --config 0 --with "suit=Mesa Prime" --config-for suit=1
retinue warframe build-stats "Vasto Prime" --unmodded --bounds --armor 300
```

An owned copy needs one distinct configuration among its active loadouts.
Otherwise select it explicitly (A is 0). For duplicate copies, use the
instance ID from the error or the [instances query](query.md#expressions).
`--unmodded` uses the catalog without checking ownership. Unmodded Warframes
are rank 30. The official definitions must be available to calculate metrics.

## Compare a buildset

Give the members names of your choice. The target defaults to `item`.
The other slots supply context, such as a Warframe passive.

```bash
retinue --json warframe build-stats --buildset - --target sidearm --bounds <<'JSON'
{
  "sidearm": {"item":"Vasto Prime","unmodded":true},
  "suit": {"item":"Mesa Prime","unmodded":true}
}
JSON
```

An owned entry can instead use `{"item":"Vasto Prime","config":0}`.
An inline `build` accepts a definition ID, class and configuration, for example
`{"build":{"definition_id":"/Lotus/Powersuits/Cowgirl/MesaPrime","class":"warframe","rank":30,"config":{"upgrade_slots":[]}}}`.
Each upgrade identifies its `topology_slot`, `item_type` and rank. A custom
`topology.regions[].slots[].id` sequence sets the visual order for elemental
pairing; the order of the upgrade records does not.

For a replacement ability, set `config.ability_override` to an object with
`Ability` (the definition path) and `Index` (0 through 3). The replaced native
ability no longer contributes. Use `config.ability_ranks` to map definition
paths to ranks 0 through 3. An explicit rank takes precedence over the usual
maximum rank on a rank-30 frame.

Check `bindings` for the actual selections. Use the keys and limits in
`conditions` to set stacks with `--effect`, for example
`--effect sidearm/galvanized-diffusion=4` on a sidearm with that mod.
An `automatic` effect follows the equipment, not a stack count. For example,
Lone Gun requires an empty primary slot. Omit automatic effects from
`--effect`, even when the displayed count is zero.

To explain a change between modes, inspect each state's `sources`. Each
source lists its contributions before the final formulas and rounding.
Follow `depends_on` from Secondary Outburst to the melee combo and then to
the upgrades and evolutions that set the starting combo. Setting
`--effect melee/combo=0` consumes the current combo without changing
`initial_combo`.

## Reproduce a typed request

For a specific saved revision or inventory cursor, pass a ReadStats JSON
file directly. A dash reads from standard input.

```bash
retinue --json warframe build-stats - <<'JSON'
{
  "selections": [
    {"role":"FRAME","loadout":{
      "definition":"/Lotus/Powersuits/Cowgirl/MesaPrime", "rank":30
    }}
  ]
}
JSON
```

For an inline loadout use the internal definition from the item catalog, not its localized display
name. Look it up with an exact [name filter](query.md#expressions):

```bash
retinue warframe query items 'name="Mesa Prime"' --fields id,name
```

A selection can also refer to saved equipment. Check the fields in
`src/protocol/warframe/stats.proto` before constructing a request with upgrades.

## Interpretation

Read the `excluded` list as well as the modes and metrics in `states`.
Omitting the Warframe rank yields a reason rather than guessed stats.
Selected effects describe the state
you chose, not a measurement of an encounter. A conditional effect can change
the range even when it is currently inactive. Missing rank, unsupported effects
and assumptions matter: read the accompanying notes before comparing two builds.
An invalid combination of roles, duplicate assignments or effect counts should
be corrected at the input.

For firearms, `--armor` models a body hit against neutral health. It does
not select an enemy or apply that enemy's damage weaknesses. For example,
a Tusk Heavy Gunner can take more Impact damage than the neutral estimate.
Compare individual hits with the matching critical tier in `outcomes`, not
the probability-weighted damage per trigger.

The [Forma planner](forma-plan.md) answers a different question: whether the
configurations fit the same slots at the requested capacity.
