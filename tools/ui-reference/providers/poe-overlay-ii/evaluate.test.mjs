import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import { mkdtemp, readFile, readdir, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import test from "node:test";
import { repositoryRoot } from "../../shared/paths.mjs";
import { states } from "./states.mjs";

const historical = path.join(repositoryRoot, "research/retinue/providers/extracted/app-poe-overlay-ii-1.73.0/dist");
const current = path.join(repositoryRoot, "research/retinue/providers/extracted/app-poe-overlay-ii-1.80.0/dist");

test("tutorial uses the active shortcut and places hints beside the relevant panel", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-tips-"));
  try {
    for (const [state, key, anchor] of [
      ["tip-evaluate", "E", "inventory"],
      ["tip-inspect", "Q", "inventory"],
      ["tip-price", "E", "notification"],
      ["tip-dps", "Q", "notification"],
      ["tip-market", "M", "market"],
      ["tip-well", "E", "inventory"],
      ["tip-expedition", "E", "notification"],
    ]) {
      const output = path.join(directory, state);
      const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
        "--state", state, "--output", output], {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, `${state}: ${result.stderr}`);
      const report = JSON.parse(await readFile(`${output}.json`, "utf8"));
      assert.deepEqual(report.errors, []);
      assert.ok(report.text.includes(`ALT+${key}`));
      assert.deepEqual(report.requested, {width: 244, height: 156});
      const side = Math.round(report.screen.height * 8 / 13);
      const right = report.screen.width - report.requested.width;
      assert.equal(report.position.x, anchor === "inventory" ? right - side : anchor === "market" ? side : right);
    }
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("Inspect shows only enabled Waystone warnings in the original renderer", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-inspect-"));
  const base = "Waystone (Tier 14)";
  const explicitMods = ["20% increased Monster Damage", "22% more Monster Life"];
  const ids = ["map_monsters_damage_+%", "map_monsters_life_+%"];
  const item = {
    name: "Desolate Route", nameAlt: "", type: base, typeLine: base, typeLineAlt: base, baseType: base,
    category: "map.waystone", identified: true, frameType: 2, rarity: "Rare", frameTypeId: "Rare",
    variants: [], sockets: [], requirements: [], properties: [], itemLevel: 80, ilvl: 80, explicitMods,
    extended: {
      hashes: {explicit: ids.map((id, i) => ["explicit.stat_" + i, [i]])},
      mods: {explicit: ids.map((id, i) => ({
        magnitudes: [{id, hash: "explicit.stat_" + i, min: 20, max: 24, value: i ? 22 : 20}],
      }))},
    },
    raw: ["Item Class: Waystones", "Rarity: Rare", "Desolate Route", base,
      "--------", "Item Level: 80", "--------", ...explicitMods].join("\n"),
  };
  try {
    for (const active of [false, true]) {
      const output = path.join(directory, active ? "enabled" : "disabled");
      const fixture = path.join(directory, "inspect.json");
      const warnings = active ? {[ids[0]]: true} : {};
      await writeFile(fixture, JSON.stringify({inspect: {item}, inspectConfig: {warnings}}));
      const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
        "--source", current, "--state", "inspect", "--fixture", fixture, "--output", output],
        {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, result.stderr);
      const report = JSON.parse(await readFile(output + ".json", "utf8"));
      assert.deepEqual(report.errors, []);
      assert.ok(report.text.includes("Desolate Route"));
      assert.equal(report.text.includes(explicitMods[0]), active);
      assert.ok(!report.text.includes(explicitMods[1]));
      assert.ok(!report.actions.some(action => action.meta?.trigger === "webTrade/search"));
    }
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("request-correlated trade responses reach the fetched listing tooltip", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-listing-"));
  try {
    const output = path.join(directory, "preview");
    const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
      "--source", current, "--state", "listing-preview", "--scale", "1.25", "--output", output],
      {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
    assert.equal(result.status, 0, result.stderr);
    const report = JSON.parse(await readFile(`${output}.json`, "utf8"));
    assert.deepEqual(report.errors, []);
    const last = report.transitions.at(-1);
    assert.equal(last.preview.bounds.x, last.content.x + last.content.width);
    assert.match(last.text, /\+90 to maximum Life/);
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("trade offers render synthetic traders in and outside town", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-offers-"));
  try {
    for (const state of ["trade-offers", "trade-alert"]) {
      const output = path.join(directory, state);
      const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
        "--state", state, "--output", output], {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, result.stderr);
      const report = JSON.parse(await readFile(`${output}.json`, "utf8"));
      assert.deepEqual(report.errors, []);
      assert.equal(report.requested.width, 322);
      assert.equal(report.position.x + report.requested.width, report.screen.width - Math.round(report.screen.height * 8 / 13));
      assert.equal(report.position.y, 0);
      assert.match(report.text, /Trade \(3\)/);
      assert.match(report.text, /Incoming \(2\)/);
      assert.match(report.text, /Outgoing \(1\)/);
      assert.match(report.text, /Nightfall/);
      assert.match(report.text, /In Area/);
      if (state === "trade-offers") {
        assert.match(report.text, /MAPS/);
      } else {
        assert.doesNotMatch(report.text, /MAPS/);
      }
    }
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("reference listings and estimates use CDN currency icons", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-currencies-"));
  try {
    for (const state of ["results", "estimate"]) {
      const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
        "--state", state, "--exercise", "tools/ui-reference/providers/poe-overlay-ii/currency-layout.mjs",
        "--output", path.join(directory, state)], {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, result.stderr);
    }
  } finally { await rm(directory, {recursive: true, force: true}); }
});

test("original renderer states and search interactions produce named full-resolution artifacts", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-evaluate-"));
  try {
    for (const state of states) {
      const output = path.join(directory, state);
      await writeFile(`${output}.error.json`, JSON.stringify({error: "previous failed capture"}));
      const scale = state === "results" ? "1.25" : "1";
      const args = ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate", "--state", state,
        "--width", "2560", "--height", "1440", "--scale", scale, "--output", output];
      if (state === "ready") args.push("--exercise", "tools/ui-reference/providers/poe-overlay-ii/search-interactions.mjs");
      if (state === "results") args.push("--exercise", "tools/ui-reference/providers/poe-overlay-ii/results-controls.mjs");
      const result = spawnSync(process.execPath, args, {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, `${state}: ${result.stderr}`);
      assert.equal(existsSync(`${output}.error.json`), false);
      const png = await readFile(`${output}.png`);
      assert.equal(png.readUInt32BE(16), 2560);
      assert.equal(png.readUInt32BE(20), 1440);
      const report = JSON.parse(await readFile(`${output}.json`, "utf8"));
      assert.deepEqual(report.errors, []);
      assert.equal(report.scenario, state);
      assert.equal(report.scale, Number(scale));
      assert.equal(report.state.appGame.resolution.height, 1440);
      assert.ok(report.transitions.length > 0);
      assert.match(await readFile(`${output}.html`, "utf8"), /data-tooltip-anchor/);
    }
    assert.ok((await readdir(directory, {withFileTypes: true})).every(entry => entry.isFile()));
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("profile rules match the original ranking, query builder and UI", {skip: !existsSync(historical)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-profile-"));
  try {
    for (const exercise of ["profile-ranking", "property-ranking", "profile-ranges", "profile-defaults", "profile-interactions", "motion", "plaque-layout", "item-layout", "evaluation-behavior", "parser-oracle"]) {
      const output = path.join(directory, exercise);
      const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
        "--source", historical, "--exercise", `tools/ui-reference/providers/poe-overlay-ii/${exercise}.mjs`, "--output", output],
        {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
      assert.equal(result.status, 0, `${exercise}: ${result.stderr}`);
      const report = JSON.parse(await readFile(`${output}.json`, "utf8"));
      assert.deepEqual(report.errors, []);
    }
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});

test("result refresh preserves the original table while searching", {skip: !existsSync(current)}, async () => {
  const directory = await mkdtemp(path.join(tmpdir(), "retinue-results-refresh-"));
  try {
    const result = spawnSync(process.execPath, ["tools/ui-reference/render.mjs", "poe-overlay-ii", "evaluate",
      "--state", "results", "--exercise", "tools/ui-reference/providers/poe-overlay-ii/results-refresh.mjs",
      "--output", path.join(directory, "refresh")],
      {cwd: repositoryRoot, encoding: "utf8", timeout: 45000});
    assert.equal(result.status, 0, result.stderr);
  } finally {
    await rm(directory, {recursive: true, force: true});
  }
});
