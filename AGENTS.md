# AGENTS

## Workflow
- Be concise.
- Keep changes scoped; commit only when requested, with title-only messages.
- Prefer clear code; comment only non-obvious reasoning.
- Keep large outputs, captures and third-party references under ignored `research/`. Inspect bounded excerpts.
- When Apollo is available, look up the optional `agent-workflow` tag.

## Architecture
- Keep `architecture/*.daedalus` in sync with ownership, dependencies, execution order and user journeys.
  Preserve stable IDs, distinguish dependencies from messages and transitions, and verify contracts against source and tests.
- Update standalone guides when behavior changes. Readers must not need private tools or notes.
- Follow [project structure](docs/developer/structure.md). Share mechanisms, not game-specific policy.
- Keep fetching, canonical data and domain computation in the daemon; presentation and input in clients.
- Share UI and rendering across desktop and overlays. Keep Blend2D execution in the renderer.
- Keep C++ exception-free. Use `std::expected` for failures and `std::optional` for absence.
- Update affected apps and tests in lockstep; follow [compatibility policy](docs/developer/daemon.md#build-identity).

## Build And Test
- Use [Make targets](docs/developer/workflows.md). Rebuild the selected flavor before manual checks; do not edit staged files.
- Run [tests](docs/developer/testing.md) for the affected behavior. Cover both sides of changed contracts.
  Use `make test-unit AREA=<area>` for a focused check, `make test-clients` for clients and `make test-service` for the daemon.
  Run broader suites when the impact crosses boundaries. Prose-only edits need no tests.
- Add regression coverage. Keep fixtures read-only and timing experiments separate from correctness tests.
- Verify the running binary and reload completion. Preserve the user's running game and services.
- Use the user service manager for isolated socket activation tests. Do not replace a running service to test a package.
- Exercise changed CLI commands. Inspect UI details and scaling with [GUI captures](docs/gui.md)
  and [overlay previews](tools/ui-reference/README.md).
- Distinguish automated checks from live verification. Ask for the game when needed; report remaining gaps.

## Game Integrations
- Use validated anchors and bounded reads, not per-build offset tables.
  Test relocation, ambiguity and structural changes.
- Failed reads are not empty state. Use existing [health reporting](docs/developer/health.md);
  untested adapters remain unverified, even when a fallback succeeds.
