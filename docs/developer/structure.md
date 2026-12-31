# System map

Retinue has one local service, three graphical clients, a launch-only companion
and two command-line programs. Follow the source from the [target list](../../src/CMakeLists.txt).
The [architecture model](../../architecture/system.daedalus) describes both ownership
and user journeys. It is not required to build or run the applications.

## Who owns what?

| Owner | Responsibility |
| --- | --- |
| `src/daemon` | Public providers, persistence, domain computation, subscriptions and health |
| `src/protocol` | Message schemas, operation types, dataset descriptors and codecs |
| `src/cli` | Terminal commands, desktop registration and the stdio MCP adapter |
| `src/inspect` | Read-only diagnostics and research tools |
| `src/warframe` and `src/poe2` | Game-specific readers, records and validation |
| `src/wfcompanion` and `src/poe2companion` | Observation, scene state, actions and presentation for one game |
| `src/wfgui` | Warframe desktop application and user preferences |
| `src/session` and `src/wayland` | Process lifetime, desktop integration and host events |
| `src/ui` and `tools/viewc` | C++ view language, layout, animation, focus and interaction |
| `src/compute` and `src/paint` | Work dependencies, display lists, repair, text and CPU rasterization |

## Follow a change

A Warframe observation goes from the companion through a
[typed operation](shared_utilities.md) to the [player store](player-data.md).
A desktop page reads a projection of that store. Switching pages changes
the desktop's selection and subscriptions, not the player's records.
A [view](../ui/first-view.md) reads observable state. Its geometry, input
targets and paint belong to the same accepted presentation. A client does
not create Blend2D contexts or choose raster cache victims.

To trace a click, start with the [desktop journeys](../../architecture/desktop-journeys.daedalus)
or [overlay states](../../architecture/overlay-ux.daedalus). A transition describes
what the user sees next. Follow `implementedBy` to the handler, then
`dependsOn` to the services it needs. A callback to a client does not make
the shared UI library depend on that client.

For a click during a redraw, follow [action publication](../../architecture/presentation.daedalus)
and [paint and repair](../../architecture/paint-compiler.daedalus).
The [frame checks](../../architecture/frame-contracts.daedalus) link each
boundary to the test that exercises it.

## Source organization

Group related C++ translation units in an owner directory. Use a primary
module interface for the public contract, implementation units for bodies
and internal partitions for shared private definitions. Keep application
views and their local models together. The [desktop layout](gui-organization.md)
and [overlay layout](companion-presentation.md) show the difference between
view-local and session-wide ownership.

Use C++23 without exceptions in first-party code. Absence and operational
failure are distinct: use `std::optional` for the former and `std::expected`
for the latter. Return errors through the feature to the person who can act
on them. A failed read must not replace the last valid data with an empty result.
