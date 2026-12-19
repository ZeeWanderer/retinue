import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import path from "node:path";
import {repositoryRoot} from "../../shared/paths.mjs";

export default async function exercise(page) {
  const link = page.getByText(/^pathofexile2?\.com\/trade$/);
  const result = await link.evaluate(link => {
    const row = link.parentElement.parentElement;
    const button = row.querySelector("button");
    const svg = button.querySelector("svg");
    const style = element => ({bounds: element.getBoundingClientRect().toJSON(),
      color: getComputedStyle(element).color, size: getComputedStyle(element).fontSize,
      decoration: getComputedStyle(element).textDecorationLine});
    return {link: style(link), prefix: style(link.parentElement), button: style(button),
      icon: {...style(svg), viewBox: svg.getAttribute("viewBox"),
        paths: [...svg.querySelectorAll("path")].map(path => path.getAttribute("d"))}};
  });
  await link.click();
  result.calls = await page.evaluate(() => window.reference.calls.filter(call => call.key === "openUrl"));
  assert.equal(result.calls.length, 1);
  assert.match(result.calls[0].args[0], /^https:\/\/www.pathofexile.com\/trade2\/search\/poe2\//);
  assert.equal(result.link.decoration, "underline");
  const asset = await readFile(path.join(repositoryRoot, "apps/poe2companion/assets/frames/refresh.svg"), "utf8");
  assert.deepEqual(result.icon.paths, [...asset.matchAll(/\bd="([^"]+)"/g)].map(match => match[1]));
  assert.equal(result.icon.bounds.width, 16);
  const methods = page.locator('[role=grid] [role=row]:has([role=gridcell]) [data-field="type"] svg');
  assert.equal(await methods.count(), 0);
  await page.evaluate(() => {
    const {store, actions} = window.reference;
    const fetch = structuredClone(actions.findLast(a => a.type === "webTrade/fetch/fulfilled"));
    fetch.payload.fetches[0].listing.type = "whisper";
    window.reference.publishListings(fetch.payload.fetches);
  });
  await methods.first().waitFor();
  assert.equal(await methods.count(), 3);
  const headers = await page.locator('[role="columnheader"]')
    .evaluateAll(nodes => nodes.filter(n => getComputedStyle(n).cursor === "pointer").map(n => n.dataset.field));
  assert.deepEqual(headers, ["price", "ilvl", "quality", "indexed"]);
  await page.locator('[role="columnheader"][data-field="ilvl"]').click();
  await page.waitForFunction(() => window.reference.actions.filter(a => a.meta?.trigger === "webTrade/search").length === 2);
  result.sort = await page.evaluate(() => window.reference.actions
    .findLast(a => a.meta?.trigger === "webTrade/search").payload[0].request.sort);
  assert.deepEqual(result.sort, {ilvl: "desc"});
  result.whileSorting = await page.locator("[role=grid] [role=row]:has([role=gridcell])").count();
  await page.evaluate(() => {
    const {store, actions, require} = window.reference;
    const old = actions.findLast(a => a.type === "webTrade/search/fulfilled").payload.search;
    const request = actions.findLast(a => a.meta?.trigger === "webTrade/search").payload[0];
    store.dispatch({type: "webTrade/search/fulfilled", payload: {
      key: require(98185).Y(request), search: {...old, id: "sorted-query",
        hits: [old.hits[2], "new-listing", old.hits[0]]},
    }});
  });
  await page.waitForFunction(() => window.reference.actions.some(a =>
    a.meta?.trigger === "webTrade/fetch" && a.payload[0].request.query === "sorted-query"));
  result.afterSortedIds = await page.evaluate(() => ({
    rows: document.querySelectorAll("[role=grid] [role=row]:has([role=gridcell])").length,
    fetchedIds: window.reference.actions.findLast(a => a.meta?.trigger === "webTrade/fetch").payload[0].request.hits,
  }));
  assert.deepEqual(result.afterSortedIds, {rows: 2, fetchedIds: ["new-listing"]});
  return result;
}
