# Inspect games

`retinue-inspect` is a separate diagnostic tool. Start with the ordinary
[doctor command](cli.md#troubleshooting) if your question is whether the
installation works. Inspect is for isolating an observation or checking a
specific resource.

## Start here

```bash
retinue-inspect --help
retinue-inspect compatibility --help
retinue-inspect warframe doctor
retinue-inspect poe2 --help
```

An installed-file check needs no running game. The Warframe doctor checks
game identity and external tools. For the daemon's view use
`retinue-inspect daemon --help`. The [CLI guide](cli.md) explains how to
check unresolved incidents.

## Player updates

```bash
retinue-inspect daemon subscribe player --limit 3
```

The first event reports the current player revision. Later events identify
the source that changed. The default includes timestamps and revision
metadata, not your inventory. Updates can coalesce between reads.

Use `--view hud` for game and collector changes or `--view full` for the
sanitized [player snapshot](query.md). Full output contains private data.

## Warframe

| Question | Command group |
| --- | --- |
| Which game is running? | `retinue-inspect warframe process` |
| Can I inspect game packages? | `retinue-inspect warframe cache --help` |
| How do I compare script metadata? | `retinue-inspect warframe script --help` |
| Which equipment pools were observed? | `retinue-inspect warframe metadata --help` |
| Did a companion receive inventory? | `retinue warframe status` |
| Are observations specific to the current screen? | `retinue-inspect warframe ui --help` |

Use the installed tool's help for command-specific arguments. Resource decompression
and script decompilation use [standalone helpers](developer/tools.md).
Keep recordings, inventory exports and logs private. Prefer a small synthetic
fixture or an anonymized summary when reporting an issue.
