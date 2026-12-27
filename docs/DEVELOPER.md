# Contributing to Retinue

[Build from source](developer/workflows.md#build), then use the smallest
[test](developer/testing.md) that exercises your change. The desktop app and
both game overlays can render previews without a running game.

## Find the owner

| Change | Start here |
| --- | --- |
| Application boundaries | [System map](developer/structure.md) |
| Command or query | [Terminal](developer/cli.md) and [query engine](developer/query-language.md) |
| Persistent data, upstream request or service restart | [Daemon](developer/daemon.md) |
| Client and service contract | [Protocol](developer/shared_utilities.md) |
| Control, window or animation | [Interface](developer/ui-sdk.md) |
| CPU execution or frame damage | [Rendering](developer/render-pipeline.md) |
| Desktop workflow | [Desktop app](developer/native-ui.md) |
| Overlay lifetime or game detection | [Companions](developer/companion.md) and [diagnostics](developer/health.md) |

[Adding a feature](developer/adding_features.md) walks through a vertical change.
For documentation-only work, [build the site](developer/documentation.md) without
compiling Retinue.
