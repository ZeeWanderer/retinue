# UI previews and references

## Retinue previews

After [building](../../docs/developer/workflows.md#build), render examples without
a running game. The standalone image commands use the staged release and
sample data:

```bash
./wfcompanion preview list
./wfcompanion preview image relic-rewards rewards.png
./poe2companion preview list
./poe2companion preview image results results.png
./wfgui --page foundry --scale 120 --preview desktop.png
```

Use `make previews PREVIEW_MEDIA=image` for both games, or select
`previews-wf` or `previews-poe2`. Set `PREVIEW_SETS=companion` to render
without external reference packages. Set `PREVIEW_BIN_DIR` to a directory
of existing binaries to skip the default development build. See
[the preview script](../../scripts/generate-previews) for scene and resolution selectors.

`make previews-gui PREVIEW_SETS=companion` captures desktop center rails at
100%, 120% and 200%. Select pages and scales with `GUI_PREVIEW_PAGES` and
`GUI_PREVIEW_SCALES` (space-separated). Omit `PREVIEW_SETS` to also compare
supported pages with AlecaFrame. Reports under `previews/warframe/gui` use
logical pixels relative to the rail. Missing measurements indicate that the
element wasn't identified in the capture.

## Reference providers

Render provider interfaces in headless Chromium. Shared browser and video helpers
live in `shared/`; each provider owns its bootstrap, fixtures and source discovery
under `providers/`. Extracted packages and generated evidence remain ignored.

Image renders include an HTML snapshot beside the image: final DOM, CSSOM styles
and form values, with scripts removed. Source assets remain linked locally.
Warframe snapshots capture the component tree before screen-position compositing;
each scene has its own filename.

Screenshots retry Chromium's transient capture failure twice. Failed scenes do
not stop the remaining resolutions or games. The final summary lists failures;
the command exits nonzero if any remain.

```bash
make ui-reference-setup
node tools/ui-reference/render.mjs --list
npm --prefix tools/ui-reference test
```

## AlecaFrame (Warframe)

```bash
./scripts/setup-ui-reference alecaframe
node tools/ui-reference/render.mjs alecaframe market-orders
make previews-wf PREVIEW_MEDIA=image PREVIEW_SETS=reference
```

Setup queries Overwolf's installer metadata and reuses or downloads the latest
compatible OPK in a local working directory. For offline setup, append an
OPK or extracted extension directory to the setup command.

Scenes: `desktop`, `foundry`, `relic-rewards`, `relic-suggestions`, `relic-planner`, `market-orders`.
Foundry renders the vendor Vue template with synthetic inventory, including card
and component close-ups. Rewards and suggestions render vendor components; planner and market use
reconstructed fixture markup with vendor styles. Do not treat those as live-app
screenshots.

## PoE Overlay II

Use the extracted provider's dist directory with `--source`. Rendering uses
the provider interface with mocked services. It does not run a real search.

```bash
node tools/ui-reference/render.mjs poe-overlay-ii evaluate --source "$PROVIDER_DIST" --state results
node tools/ui-reference/render.mjs poe-overlay-ii evaluate --source "$PROVIDER_DIST" --state inspect
```

Compare [Evaluate](../../src/poe2companion/views/evaluate_p.view.cppm) at the
same scale and with the same scenario. Verify action order and visible
states as well as dimensions. A screen capture cannot establish how a
selection changes on keyboard input.

## Compare renders

```bash
node tools/ui-reference/compare.mjs --reference original.png --companion native.png --output comparison
```

The original is on the left and Retinue on the right. Transparent margins
are removed without resizing either image. Keep actual game captures and
provider packages outside the published documentation.
