import test from "node:test";
import assert from "node:assert/strict";
import { compareLayout } from "./gui-layout.mjs";

test("crosswalk preserves measured units and distinguishes Qt source constants", () => {
  const bounds = { x: 10, y: 20, width: 37, height: 37 };
  const pixels = { x: 112.5, y: 75, width: 46.25, height: 46.25 };
  const report = compareLayout("foundry", {
    scale: 1.25, crop: { x: 100, y: 50, width: 640, height: 480 }, regions: [
      { target: "page.part#0", bounds: pixels, visible: pixels },
      { target: "left-rail#0", bounds, visible: bounds },
    ],
  }, { elements: { ".foundryObjectComponentsComponent": [{ bounds }] } });
  assert.equal(report.controls.length, 1);
  const part = report.components.find(c => c.name === "Component");
  assert.deepEqual(part.native.bounds, bounds);
  assert.equal(part.native.elements.length, 1);
  assert.equal(part.qt.diameter, 39);
  assert.match(part.qt.source, /player_item_grid_widget.cpp$/);
  assert.match(part.qt.source, /^https:\/\/github.com\/ZeeWanderer\/retinue\/blob\/eaae51a\//);
  assert.equal(part.qt.historical, true);
  assert.equal(part.aleca.elements.length, 1);
  assert.equal(report.units, "logical_pixels");
});

test("absent elements remain absent, not a claimed match", () => {
  const report = compareLayout("mastery", {}, undefined);
  assert.equal(report.components[0].native.bounds, null);
  assert.deepEqual(report.components[0].aleca.elements, []);
});

test("summary plaques pair with their corresponding reference, not all three", () => {
  const plaques = ["Game content", "Star Chart", "Intrinsics"].map(text => ({ text }));
  const report = compareLayout("mastery", {}, { elements: { ".masteryHelperMidRect": plaques } });
  assert.deepEqual(report.components.slice(0, 3).map(c => c.aleca.elements), plaques.map(p => [p]));
});
