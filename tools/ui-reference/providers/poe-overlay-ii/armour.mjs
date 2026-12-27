import assert from "node:assert/strict";

// Exercise the renderer, not the provider's ranking service. Keep one hidden
// line to distinguish the disclosure from an ordinary explicit modifier.
export function armour(listing) {
  const base = listing ? "Sacrificial Regalia" : "Runeforged Explorer Armour";
  const level = listing ? 82 : 38;
  const property = (name, type, value, kind = 1, displayMode = 0) =>
    ({name, type, values: [[String(value), kind]], displayMode});
  const explicitMods = listing ? [
    "+144 to Evasion Rating", "+41 to maximum Energy Shield", "9.6 Life Regeneration per second",
    "74 to 113 Physical Thorns damage", "+60 to maximum Life", "+3 to Strength", "+12% to Lightning Resistance",
  ] : [
    "45% increased Armour and Evasion", "+59 to Armour", "+55 to Evasion Rating", "+39 to Spirit",
    "10.9 Life Regeneration per second", "+21% to Lightning Resistance", "+6 to Strength",
  ];
  const ids = explicitMods.map((_, i) => `explicit.stat_${i + 1}`);
  return {
    name: listing ? "Example" : "Sorrow Shroud", type: base, baseType: base, typeLine: base,
    raw: listing ? undefined : ["Item Class: Body Armours", "Rarity: Rare", "Sorrow Shroud", base,
      "--------", "Quality: +20% (augmented)", "Armour: 362 (augmented)", "Evasion Rating: 325 (augmented)",
      "Runic Ward: 89 (augmented)", "--------", "Requires: Level 33, 31 Str, 31 Dex", "--------",
      "Item Level: 38", "--------", ...explicitMods].join("\n"),
    nameAlt: "", category: "armour.chest", frameTypeId: "Rare", frameType: 2, rarity: "Rare",
    identified: true, variants: [], sockets: [], itemLevel: level, ilvl: level,
    requirements: [property("Level", 62, listing ? 65 : 33, 0),
      property("Str", 63, listing ? 72 : 31, 0, 1), property("Dex", 64, listing ? 72 : 31, 0, 1),
      ...(listing ? [property("Int", 65, 72, 0, 1)] : [])],
    properties: listing ? [
      property("Armour", 16, 273), property("Evasion Rating", 17, 392), property("Energy Shield", 18, 119),
    ] : [
      property("Quality", 6, "+20%"), property("Armour", 16, 362),
      property("Evasion Rating", 17, 325), property("Runic Ward", 54, 89),
    ],
    implicitMods: listing ? ["+1 to Level of all Corrupted Skill Gems"] : [],
    explicitMods,
    extended: {
      hashes: {explicit: ids.map((hash, i) => [hash, [i]])},
      mods: {pseudo: [], explicit: ids.map((hash, i) => {
        const value = Number.parseFloat(explicitMods[i]);
        return {magnitudes: [{hash, value, min: value, max: value}], enriched: {hidden: !listing && !i}};
      })},
    },
  };
}

export function exactArmour() {
  const item = armour(false);
  const hash = "desecrated.stat_6";
  item.desecratedMods = [item.explicitMods[5]];
  item.extended.mods.explicit[5].enriched.copy = true;
  item.extended.hashes.desecrated = [[hash, [0]]];
  item.extended.mods.desecrated = [{magnitudes: [{hash, value: 21, min: 21, max: 25}]}];
  return item;
}

export async function compareArmour(page, sample, hover, record) {
  await page.evaluate(({item, ids}) => {
    const fetches = ids.map(id => ({id, item, listing: {
      type: "secure", indexed: "2026-10-13T09:58:00Z", price: {amount: 35, currency: "exalted"},
      account: {name: "ExampleOne", online: {league: "Forbidden Rites"}},
    }}));
    window.reference.store.dispatch({type: "webTrade/fetch/fulfilled", payload: {type: "search", fetches}});
  }, {item: armour(true), ids: sample.results.listings.map(row => row.id)});
  const button = page.locator('[data-field="showItem"] button').first();
  await button.waitFor({state: "visible"});
  const plain = await record("armour filters");
  assert.match(plain.text, /Requires Level: 33\s+Requires 31 Str\s+Requires 31 Dex\s+Quality: \+20%\s+Armour: 362\s+Evasion Rating: 325\s+Runic Ward: 89/);
  assert.match(plain.text, /Show 1 Hidden Mod\s+Modifiable/);
  if (!hover) return;
  await button.hover();
  const tooltip = page.getByRole("tooltip");
  await tooltip.waitFor({state: "visible"});
  await tooltip.evaluate(node => Promise.all(node.getAnimations({subtree: true}).map(a => a.finished)));
  const preview = await record("compare armour");
  const bounds = preview.preview.bounds;
  assert.equal(bounds.x, plain.content.x + plain.content.width);
  assert.equal(bounds.y, plain.content.y + 4);
  assert.equal(bounds.width, 418);
  assert.equal(await tooltip.locator("input").count(), 0);
  const text = await tooltip.innerText();
  assert.match(text, /Sacrificial Regalia\s+Item Rarity: Rare\s+Item Level: 82\s+Requires Level: 65, 72 Str, 72 Dex, 72 Int\s+Armour: 273\s+Evasion Rating: 392\s+Energy Shield: 119/);
  assert.equal(text.match(/Armour:/g)?.length, 1);
}
