# Shared polarity solver

The solver chooses one board for all members, then assigns mods subject to
the individual constraints. A board that fits the currently selected member
can still be invalid for the group. A saved request names a group and revision;
resolve the entire [snapshot](../../src/daemon/warframe/planner/snapshot.cpp)
before solving.

## Saved results

The [planner](../../src/daemon/warframe/planner/service.cpp) distinguishes
an explicit solve from a read by group, revision and result stamp. A solve
can use a restored inventory. Its input is the selected equipment copy if
available, otherwise the saved baseline. Authored configurations remain
independent of the player's inventory.

The [result owner](../../src/daemon/warframe/planner/results.cpp) checks the
copy's topology inputs and the digests of the catalog partitions actually
consumed. Inventory counts, XP and cache eviction do not revoke a result.
A confirmed change retires it. Missing catalog partitions or unobserved
inventory suspend reads without erasing the result. While inventory is missing,
a new solve cannot replace a verified owned result with a saved baseline.
The [ordered store](../../src/daemon/storage/store.cpp) checks the
revision again at commit. Directory subscribers receive new result stamps
and invalidations without treating them as edits. Duplicate calculations
don't advance the directory.

## Search

The [solver](../../src/daemon/warframe/planner/solver.cpp) validates the
slot and polarity vocabulary and explores candidate boards with a lower
bound on remaining cost. Ordinary changes cost one, Omni changes four and
Umbral changes six. These are search weights, not platinum prices. Matching
a normal mod rounds half its drain upward. Bonus slots use a different rule.

For each candidate, reserve fixed mods and apply aura or stance bonuses first.
If the remaining positions cannot change elemental combinations, solve a
minimum-cost matching between mods and available slots. Otherwise search in
slot order, preserving the requested element pairs. Unspecified positions
are flexible: their temporary solver indices never appear as source slots.

Compare cost first, then changes and preference constraints. A search limit
is not proof of impossibility. Return an optimal result only when the search
establishes it. Keep input validation failures distinct from valid problems
that have no solution.

[Worked example](../forma-plan.md) | [Planner tests](../../test/daemon/planner.py)
