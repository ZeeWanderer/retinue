# Dataset queries

The [query guide](../query.md) describes the syntax. The implementation
keeps discovery and evaluation separate: `retinue.datasets` exposes the
field descriptors to local clients. `retinue.daemon.query` binds a filter to
one dataset and evaluates it against an immutable source revision.

## From filter to page

1. Validate names, order and output columns. Resolve typed comparisons and
   alternatives before scanning rows.
2. Acquire the source required by the dataset. Do not substitute an empty
   collection for a missing observation.
3. Evaluate the boolean expression using one query clock. Use a stable
   source position to break ordering ties.
4. Project the requested fields only. Carry the revision and time through
   continuation pages. Reject a revision or clock change instead of stitching
   two different datasets together.

Expression depth, scan work, output size and page length have separate
bounds. Dotted names can address dynamic records. An absent field remains
null, not the empty string. For player data the [representation](player-data.md)
also affects row identity.

[Evaluation](../../src/daemon/query.cpp) | [Continuation tests](../../test/daemon/tools.py)
