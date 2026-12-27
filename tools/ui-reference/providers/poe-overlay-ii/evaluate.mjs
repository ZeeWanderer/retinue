import { mkdir, readFile, rm, writeFile } from "node:fs/promises";
import { saveWindowHtml } from "../../shared/snapshot.mjs";
import { captureScreenshot } from "../../shared/screenshot.mjs";
import path from "node:path";
import { pathToFileURL } from "node:url";
import { parseArgs } from "node:util";
import { chromium } from "playwright-core";
import { repositoryRoot as root } from "../../shared/paths.mjs";
import { states, exerciseState } from "./states.mjs";
import { armour, exactArmour } from "./armour.mjs";
import { prepareCurrencies } from "./currencies.mjs";

const { values } = parseArgs({ options: {
  source: { type: "string", default: path.join(root, "research/retinue/providers/extracted/app-poe-overlay-ii-1.80.0/dist") },
  output: { type: "string" },
  scale: { type: "string", default: "1" },
  width: { type: "string", default: "1920" },
  height: { type: "string", default: "1080" },
  state: { type: "string", default: "ready" },
  "list-states": { type: "boolean" },
  fixture: { type: "string" },
  selector: { type: "string" },
  exercise: { type: "string" },
} });
const fixture = values.fixture ? JSON.parse(await readFile(values.fixture, "utf8")) : {};
if (["armour", "armour-preview", "armour-estimate"].includes(values.state))
  fixture.evaluate = {item: armour(false), ...fixture.evaluate};
if (values.state === "armour-exact")
  fixture.evaluate = {item: exactArmour(), ...fixture.evaluate};
if (values.state === "weapon") {
  const cases = JSON.parse(await readFile(path.join(root, "test/fixtures/poe2_trade_properties.json"), "utf8"));
  const bow = cases.find(c => c.category === "weapon.bow" && c.rarity === "Rare" && !c.corrupted);
  const raw = await readFile(path.join(root, "test/fixtures/poe2_property_weapon.txt"), "utf8");
  fixture.evaluate = {item: {raw, category: bow.category, properties: bow.properties}, ...fixture.evaluate};
}
const scale = Number(values.scale);
if (!Number.isFinite(scale) || scale < 0.5 || scale > 3) throw new Error("Invalid scale");
const screen = { width: Number(values.width), height: Number(values.height) };
if (!Number.isInteger(screen.width) || !Number.isInteger(screen.height) ||
    screen.width < 640 || screen.width > 7680 || screen.height < 640 || screen.height > 4320) {
  throw new Error("Invalid resolution");
}
const inspect = values.state === "inspect";
const trades = ["trade-offers", "trade-alert"];
const hints = {
  "tip-evaluate": "ingame-evaluate-item-context",
  "tip-inspect": "ingame-inspect-waystone-context",
  "tip-market": "ingame-market-context",
  "tip-price": "ingame-evaluate-static",
  "tip-dps": "ingame-inspect-static",
  "tip-well": "ingame-evaluate-well-context",
  "tip-expedition": "ingame-evaluate-expedition-context",
};
if (values["list-states"]) {
  console.log([...states, "inspect", ...trades, ...Object.keys(hints)].join("\n"));
  process.exit(0);
}
const trade = trades.includes(values.state);
const hint = hints[values.state];
const panel = trade ? "trade" : hint ? "tutorial" : inspect ? "inspect" : "evaluate";
if (!inspect && !trade && !hint && !states.includes(values.state)) throw new Error(`Unknown state: ${values.state}`);
const output = values.output ?? path.join(root, `previews/poe2/${screen.width}x${screen.height}/reference/${panel}`);
const exchange = values.state === "exchange";
const itemFixture = exchange ? "evaluate-exchange.json" : "evaluate-reference.json";
const sample = JSON.parse(await readFile(path.join(root, "test/poe2companion/fixtures", itemFixture), "utf8"));
await mkdir(path.dirname(output), { recursive: true });
const currencies = inspect || trade || hint ? { assets: [], groups: [] } : await prepareCurrencies();
const browser = await chromium.launch({ headless: true, args: ["--allow-file-access-from-files"] });
const errors = [];
try {
  const page = await browser.newPage({ viewport: { width: 840, height: Math.round(screen.height / scale) }, deviceScaleFactor: scale });
  await page.clock.setFixedTime(new Date("2026-10-13T10:00:00Z"));
  page.on("pageerror", error => errors.push(error.stack));
  page.on("console", message => { if (message.type() === "error") errors.push(message.text()); });
  page.on("requestfailed", request => errors.push(`${request.url()}: ${request.failure()?.errorText}`));
  await page.route(/^https?:\/\//, route => route.abort());
  for (const [url, body] of currencies.assets) {
    await page.route(url, route => route.fulfill({body, contentType: "image/png"}));
  }
  await page.addInitScript(({fixture, sample, screen, scenario, currencyGroups, hint}) => {
    const noop = () => {};
    const event = { addListener: noop, removeListener: noop };
    window.overwolf = { games: { inputTracking: { onMouseDown: event, onKeyDown: event } } };
    const chunks = window.rspackChunk_apps_poe2 = [];
    let push = Array.prototype.push;
    Object.defineProperty(chunks, "push", {
      get: () => { const forward = push; return chunk => {
        // Renderer bootstrap modules in 1.73, 1.76, 1.79 and 1.80 respectively.
        const entry = [92740, 85533, 75923, 63531].find(id => chunk[1]?.[id]);
        if (entry) {
          const initialize = chunk[1][entry];
          chunk[1][entry] = (module, exports, require) => {
            initialize(module, exports, require);
            const render = exports.C;
            module.exports = { C: async (...args) => {
              window.renderPhase = "initializing";
              await render(...args);
              window.renderPhase = "mounted";
            } };
          };
        }
        const bootstrap = [86278, 6869].find(id => chunk[1]?.[id]);
        if (bootstrap) {
          chunk[1][bootstrap] = (module, exports, require) => {
            exports.bootstrap = async options => {
              const reducer = options.redux.reducer;
              let state = structuredClone(reducer(undefined, { type: "@@init" }));
              state.userSettings.locale = require(6489).h.English;
              state.userSettings.zoom = 1;
              state.app.windowStates[options.name] = "normal";
              state.appGame.resolution = { ...screen, logicalWidth: screen.width, logicalHeight: screen.height };
              if (hint) {
                state.tutorial.activeHint = hint;
                state.app.hotkeys[24886] = {evaluate: "Alt+E", inspect: "Alt+Q", market: "Alt+M"};
              } else if (scenario === "trade-offers" || scenario === "trade-alert") {
                state.tradeConfig.overlayEnabled = true;
                state.tradeConfig.overlayPinned = true;
                state.trade.area = scenario === "trade-offers" ? {name: "Hideout", isHideoutOrTown: true} : {name: "Dreadnought", isHideoutOrTown: false};
                state.trade.offers = [
                  {id: "1", direction: "incoming", player: "Stormcaller", itemName: "Sapphire Ring",
                    typeLine: "Sapphire Ring", price: {amount: 3, currency: "exalted"}},
                  {id: "2", direction: "incoming", player: "Nightfall", itemName: "Terror Carving Waystone (Tier 15)",
                    typeLine: "Waystone (Tier 15)", price: {amount: 5, currency: "exalted"}},
                  {id: "3", direction: "outgoing", player: "SilverLeaf", itemName: "20 Chaos Orb",
                    typeLine: "Chaos Orb", price: {amount: 2, currency: "divine"}},
                ].map(offer => ({...offer, type: "item", message: "", receivedAt: Date.now() - 10_000,
                  stash: "Maps", stashX: 7, stashY: 3}));
                state.trade.selectedId = "2";
                state.trade.playerJoined = {Nightfall: true};
              } else {
                state.webTradeConfig.league = sample.evaluation.league;
                state.webTradeConfig.language = "en";
                state.webTradeData.leagues = sample.evaluation.leagues;
                state.webTradeData.staticGroups = currencyGroups;
                if (scenario === "mixed-results") {
                  state.pricing.currencies = ["exalted", "divine"];
                  state.pricingData.league = state.webTradeConfig.league;
                  state.pricingData.latestTimestamp = Date.now();
                  state.pricingData.prices = {divine: {exalted: [{price: 200, stock: 10, timestamp: Date.now()}]}};
                }
                if (scenario !== "inspect") state.evaluateConfig.profiles = [
                  { id: "bases", name: "Crafting Base", categories: ["base"], modsConfig: { minRange: 0, selectedTypes: ["implicit", "fractured", "skill"], copySelectedFromPrevious: false }, preset: true },
                  { id: "nomods", name: "Quick Price", categories: ["nonunique", "base"], modsConfig: { minRange: 0, selectedTypes: [], copySelectedFromPrevious: false }, preset: true },
                  { id: "allmods", name: "Exact Match", categories: ["unique", "unmodifiable", "relic-flask"], modsConfig: { minRange: 0, selectedTypes: [], copySelectedFromPrevious: false }, preset: true },
                  { id: "fuzzy", name: "Broad (-10%)", categories: ["nonunique", "unique", "unmodifiable", "relic-flask", "base"], modsConfig: { minRange: .1, selectedTypes: [], copySelectedFromPrevious: true } },
                ];
                const item = sample.evaluation.item;
                if (scenario === "exchange") {
                  const property = require(29924);
                  state.pricing.currencies = ["exalted", "divine"];
                  state.pricingData.league = state.webTradeConfig.league;
                  state.pricingData.latestTimestamp = Date.now();
                  const history = sample.estimate.history;
                  state.pricingData.prices = {[item.exchange_id]: {[sample.estimate.currency]: history.map((price, i) => ({
                    price, stock: 10, timestamp: sample.estimate.sample_times[i],
                  }))}};
                  const count = `${item.stack_size}/10`;
                  state.evaluate.item = {
                    name: "", type: item.base, typeLine: item.base, baseType: item.base,
                    nameAlt: "", category: "currency", frameTypeId: require(47746).y.Currency,
                    identified: true, variants: [], sockets: [], requirements: [], explicitMods: [],
                    properties: [{name: "Stack Size", type: property.l.StackSize, values: [[count, 0]], displayMode: 0}],
                    extended: {hashes: {}, mods: {}},
                    raw: `Item Class: Stackable Currency\nRarity: Currency\n${item.base}\n--------\nStack Size: ${count}`,
                  };
                } else if (scenario === "unique-choices" || scenario === "unique-picked") {
                  const base = "Gold Ring";
                  const variants = ["Andvarius", "Perandus Seal", "Ventor's Gamble"].map(name => ({name, typeLine: base}));
                  state.evaluate.item = {
                    name: "", nameAlt: "", type: base, typeLine: base, typeLineAlt: base, baseType: base,
                    category: "accessory.ring", frameTypeId: require(47746).y.Unique, rarity: "Unique", frameType: 3,
                    itemLevel: 82, ilvl: 82, identified: false, variants, sockets: [], requirements: [], properties: [],
                    explicitMods: [], extended: {hashes: {}, mods: {}},
                    raw: "Item Class: Rings\nRarity: Unique\nGold Ring\n--------\nItem Level: 82\n--------\nUnidentified",
                  };
                } else if (scenario === "gem-auto") {
                  const property = require(29924);
                  state.evaluate.item = {
                    name: "", type: "Tame Beast", typeLine: "Tame Beast", baseType: "Tame Beast",
                    nameAlt: "", category: "gem.activegem", frameTypeId: require(47746).y.Gem,
                    identified: true, variants: [], sockets: [], explicitMods: [],
                    requirements: [{name: "Level", type: 62, values: [["52", 0]], displayMode: 0},
                      {name: "Dex", type: 64, values: [["92", 0]], displayMode: 1}],
                    properties: [{name: "Level", type: property.l.GemLevel, values: [["13", 0]], displayMode: 0},
                      {name: "Sockets", type: property.l.GemSockets, values: [["2", 0]], displayMode: 0}],
                    extended: {hashes: {}, mods: {}},
                    raw: "Item Class: Skill Gems\nRarity: Gem\nTame Beast\n--------\nLevel: 13\n--------\nRequires: Level 52, 92 Dex\n--------\nSockets: G G",
                  };
                } else {
                  const card = {
                    name: item.name, type: item.base, typeLine: item.base, baseType: item.base,
                    nameAlt: "", category: "accessory.ring",
                    rarity: "Rare", frameTypeId: require(47746).y.Rare, itemLevel: 82, ilvl: 82, identified: true,
                    variants: [], sockets: [], properties: [], requirements: [],
                    explicitMods: item.modifiers.map(mod => mod.text),
                    extended: {
                      hashes: { explicit: item.modifiers.map((mod, i) => [mod.id, [i]]) },
                      mods: { pseudo: [], explicit: item.modifiers.map(mod => ({ magnitudes: [
                        { hash: mod.id, value: mod.min, min: mod.min, max: mod.min },
                      ] })) },
                    },
                    raw: "Item Class: Rings\nRarity: Rare\nGloom Finger\nGold Ring\n--------\nItem Level: 82\n--------\n+80 to maximum Life\n+35% to Fire Resistance\n+28% to Cold Resistance",
                  };
                  if (scenario === "inspect") state.inspect.item = {...card, typeLineAlt: item.base};
                  else state.evaluate.item = card;
                }
                if (scenario === "cooldown") {
                  state.webRateLimit.policies.preview = {name: "preview", rules: [], retryAfterTimestamp: Date.now() + 10000};
                  state.webRateLimit.resourceToPolicyMap["/api/trade2/search"] = "preview";
                }
              }
              for (const [slice, value] of Object.entries(fixture)) {
                if (!(slice in state)) throw new Error(`Unknown vendor state slice: ${slice}`);
                state[slice] = { ...state[slice], ...value };
              }
              if (scenario === "weapon") {
                const item = state.evaluate.item;
                const types = require(29924).l;
                Object.assign(item, {
                  name: "Dusk Flight", nameAlt: "", typeLine: "Short Bow", type: "Short Bow", baseType: "Short Bow",
                  frameTypeId: require(47746).y.Rare, rarity: "Rare", frameType: 2, ilvl: 80, itemLevel: 80,
                  identified: true, variants: [], sockets: [], requirements: [], explicitMods: [],
                  properties: item.properties.map(p => ({name: p.name, type: types[p.type],
                    values: p.values.map(value => [value, 0]), displayMode: 0})),
                  extended: {hashes: {}, mods: {}},
                });
                // Run the original 1.80 quality and damage steps, in main-process order.
                const property = require(79871), damage = require(49941);
                const fields = property.R(item.properties);
                damage.g(item.extended, fields, property.A(fields[types.Quality], 0), require(18894).O(item.extended));
                damage.s(item);
              }
              const listeners = new Set();
              const actions = [];
              const requests = new Map();
              const store = {
                getState: () => state,
                subscribe: fn => { listeners.add(fn); return () => listeners.delete(fn); },
                dispatch: action => {
                  actions.push(action);
                  const trigger = action.meta?.trigger;
                  // The trade reducer accepts results only for an outstanding request.
                  if (action.type === "ALIASED" && ["webTrade/search", "webTrade/exchange", "webTrade/fetch"].includes(trigger)) {
                    const meta = {arg: action.payload[0], requestId: String(actions.length)};
                    requests.set(trigger, meta);
                    state = reducer(state, {type: `${trigger}/pending`, meta});
                  } else {
                    const key = action.type.replace(/\/(fulfilled|rejected)$/, "");
                    const meta = requests.get(key);
                    if (meta) requests.delete(key);
                    state = reducer(state, meta ? {meta, ...action} : action);
                  }
                  listeners.forEach(fn => fn());
                  return action;
                },
              };
              function publishListings(fetches) {
                const request = actions.findLast(action => action.meta?.trigger === "webTrade/fetch");
                store.dispatch(request);
                store.dispatch({type: "webTrade/fetch/fulfilled", payload: {type: "search", fetches}});
              }
              window.reference = { store, require, calls: [], actions, publishListings };
              const api = new Proxy({}, { get: (_, key) => {
                if (key === "then") return undefined;
                return (...args) => {
                  window.reference.calls.push({ key, args });
                  return key === "setZoom" ? Promise.resolve() : noop;
                };
              } });
              return { name: options.name, store, ipc: api, app: api, browser: api,
                hotkeys: api, inputSystem: api, updater: api };
            };
          };
        }
        return forward.call(chunks, chunk);
      }; },
      set: value => { push = value; },
    });
  }, {fixture, sample, screen, scenario: values.state, currencyGroups: currencies.groups, hint});
  await page.goto(pathToFileURL(path.join(values.source, `renderer/ingame-${panel}.html`)).href);
  try {
    await page.waitForFunction(() => window.renderPhase === "mounted" && window.reference?.calls.some(call => call.key === "setSize"));
  } catch (cause) {
    const phase = await page.evaluate(() => window.renderPhase);
    throw new Error(`Original ${panel} did not size its window (${phase ?? "not initialized"}): ${errors.slice(0, 3).join("\n")}`, {cause});
  }
  const requested = await page.evaluate(() => window.reference.calls.filter(call => call.key === "setSize").at(-1).args[0]);
  if (requested?.width > 0 && requested?.height > 0) {
    await page.setViewportSize({ width: Math.round(requested.width / scale), height: Math.round(requested.height / scale) });
  }
  await page.mouse.move(800, 1000);
  await page.waitForTimeout(350);
  await page.evaluate(() => document.fonts.ready);
  const transitions = inspect || trade || hint ? [] : await exerciseState(page, values.state, sample);
  await page.evaluate(() => Promise.all([...document.images].map(img => img.decode().catch(() => {}))));
  if (values.exercise) {
    try {
      const { default: exercise } = await import(pathToFileURL(path.resolve(values.exercise)).href);
      const result = await exercise(page);
      await writeFile(`${output}.interactions.json`, JSON.stringify(result, null, 2));
    } catch (error) {
      errors.push(`Exercise: ${error.stack}`);
    }
  }
  if (values.selector) {
    await captureScreenshot(page.locator(values.selector).first(), { path: `${output}-element.png`, omitBackground: true });
  }
  await saveWindowHtml(page, `${output}.html`);
  const report = await page.evaluate(() => ({
    state: window.reference?.store.getState(), calls: window.reference?.calls, actions: window.reference?.actions,
    text: document.body.innerText, phase: window.renderPhase,
    scripts: [...document.scripts].map(script => script.src),
    elements: [...document.querySelectorAll("#app *")].flatMap(element => {
      const rect = element.getBoundingClientRect();
      if (!rect.width || !rect.height) return [];
      const style = getComputedStyle(element);
      return [{ tag: element.tagName, class: element.className, text: element.children.length ? undefined : element.textContent,
        bounds: { x: rect.x, y: rect.y, width: rect.width, height: rect.height },
        style: Object.fromEntries(["display", "position", "font", "color", "background", "padding", "gap", "border", "borderRadius", "gridTemplateColumns", "flexDirection", "webkitAppRegion"].map(key => [key, style[key]])) }];
    }),
  }));
  const position = trade || hint
    ? report.calls.filter(call => call.key === "setPosition").map(call => ({x: call.args[0].left, y: call.args[0].top})).at(-1)
      ?? {x: 0, y: 0}
    : {x: Math.max(0, Math.round((screen.width - (inspect ? 424 : 556) * scale) / 2)), y: Math.round(32 * scale)};
  await writeFile(`${output}.json`, JSON.stringify({ ...report, screen, scale, scenario: values.state, requested,
    position: {...position, source: trade || hint ? `initial ${panel} placement` : "fixture; the provider retains the user's window position"}, transitions, errors }, null, 2));
  const windowImage = await captureScreenshot(page, { omitBackground: true });
  const frame = await browser.newPage({viewport: screen, deviceScaleFactor: 1});
  await frame.setContent(`<html style="background:transparent"><body style="margin:0;overflow:hidden">
    <img style="position:absolute;left:${position.x}px;top:${position.y}px" src="data:image/png;base64,${windowImage.toString("base64")}">
    </body></html>`);
  await frame.locator("img").evaluate(image => image.decode());
  await captureScreenshot(frame, { path: `${output}.png`, omitBackground: true });
  console.log(`${output}.png\n${output}.json\n${output}.html`);
  const itemName = hint ? "Tip" : trade ? "Trade (3)" : report.state?.[panel].item?.name || report.state?.[panel].item?.typeLine;
  if (errors.length || !itemName || !report.text.includes(itemName)) process.exitCode = 1;
  else await rm(`${output}.error.json`, {force: true});
} catch (error) {
  await writeFile(`${output}.error.json`, JSON.stringify({error: error.stack, errors}, null, 2));
  throw error;
} finally {
  await browser.close();
}
