# Public exports

The [export owner](../../src/daemon/warframe/exports.cpp) resolves the
official index and versioned partitions. Names, definitions and recipes
used in a single catalog must belong to a compatible release. A new index
does not authorize publication of half a replacement.

Load only the requested parts. Validate downloaded data before replacing
a local partition. A temporarily unavailable manifest need not block reads
from a verified local copy. On a schema change, exercise the consumers
that actually join rows, not just a successful download.

Compare `retinue warframe query items --limit 5` with the visible
[Codex](entities.md). To recheck the provider use
`retinue warframe refresh recipes` for the lightweight check or
`retinue warframe refresh exports` for all files. [Manual updates](../data-sources.md#manual-updates)
lists narrower options. The [reference tests](../../test/daemon/reference.py)
use controlled inputs and do not require game access.

The [local reader](../../src/daemon/warframe/reference/local.cpp) binds a
[snapshot query](../query.md#local-catalogs) to one open directory and
selects only known filenames. Its file reads feed the same row decoders
and projections without acquiring, replacing or refreshing a managed
product. A continuation rechecks the content revision before returning rows.
