# Item identity

Use canonical item paths for ownership and recipe joins. A display name
can correspond to a blueprint, its crafted component or a complete item.
A Market slug identifies a listing, not an inventory stack.

## Distinct projections

- Items and Codex can share a source but have different visibility rules.
- A crafted component counts toward crafting, not an offer to sell its blueprint.
- A complete set needs the required quantity of each listed part. A missing
  ask or bid is unknown, not a price of zero.
- Relic family, fissure tier, code and refinement have distinct meanings.
  In particular an Omnia fissure is not a specific relic family.

The [appraisal projection](../../src/daemon/warframe/appraisals.cpp) binds
to a player revision. A delayed quote may change a valuation, but it must
not replace that player's acquisition or mastery facts. See
[relic joins](../../src/daemon/warframe/recommendations.cpp) and
[tests](../../test/daemon/relics.py).
