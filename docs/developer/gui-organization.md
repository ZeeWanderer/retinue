# Desktop source organization

Start in `src/wfgui`. Each feature keeps its views, local state and
implementation together. A file ending in `_p.view.cppm` is an internal
component partition, not a standalone executable.

| Change | Location |
| --- | --- |
| Startup, previews and sample data | `src/wfgui/main.cpp`, `src/wfgui/capture.cppm`, `src/wfgui/examples.cppm` |
| Navigation, title and search | `src/wfgui/shell` |
| Shared preferences and session | `src/wfgui/domain` |
| Foundry, mastery, inventory and relics | `src/wfgui/collection` |
| World timers and fissures | `src/wfgui/rail` |
| Account and orders | `src/wfgui/market` |
| Equipment, groups, cards and planning | `src/wfgui/builds` |

`src/wfgui/views.cpp` supplies the root environment. Use a model next
to its view for presentation choices. Move a dependency to the domain only
when multiple independent views need the same owner. A shared UI mechanism
belongs in `src/ui`. Fetching, pricing and calculations belong in
[the service](daemon.md).
