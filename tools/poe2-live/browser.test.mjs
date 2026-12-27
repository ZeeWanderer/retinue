// Invoked by the opt-in service-live round trip. Never use an existing browser profile.
import { chromium } from '../ui-reference/node_modules/playwright-core/index.mjs';
import assert from 'node:assert/strict';
import { mkdir, mkdtemp, readFile, rm } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { setTimeout as wait } from 'node:timers/promises';

await mkdir(new URL('../../research/', import.meta.url), {recursive:true});
const temp = await mkdtemp(fileURLToPath(new URL('../../research/poe2-browser-', import.meta.url)));
let context;
try {
  const dir = process.env.RETINUE_TEST_EXTENSION ?? fileURLToPath(new URL('./extension', import.meta.url));
  const manifest = JSON.parse(await readFile(dir + '/manifest.json', 'utf8'));
  assert.deepEqual(manifest.permissions, ['activeTab', 'scripting']);
  assert.equal(manifest.host_permissions, undefined);
  context = await chromium.launchPersistentContext(temp + '/profile', {
    channel: 'chromium', headless: true,
    executablePath: process.env.RETINUE_TEST_CHROMIUM,
    ignoreDefaultArgs: ['--disable-background-timer-throttling', '--disable-renderer-backgrounding'],
    args: ['--enable-unsafe-extension-debugging', '--disable-extensions-except=' + dir, '--load-extension=' + dir],
  });
  const worker = context.serviceWorkers()[0] ?? await context.waitForEvent('serviceworker', {timeout: 5000});
  await context.route('**/*', route => route.fulfill({
    contentType:'text/html', body:'<div class="resultset"><div class="row" data-id="old"></div></div>'
  }));
  const page = context.pages()[0];
  await page.goto('https://pathofexile2.com/de/trade/search/poe2/Trade%20League/ABC123/live');
  const id = new URL(worker.url()).host;
  const browser = await context.browser().newBrowserCDPSession();
  const {targetInfos} = await browser.send('Target.getTargets', {filter: [{type:'tab'}]});
  assert.equal(targetInfos.length, 1);
  const {targetId} = targetInfos[0];
  const toggle = async () => {
    try {
      await browser.send('Extensions.triggerAction', {id, targetId});
    } catch (error) {
      if (!error.message.includes("wasn't found")) throw error;
      throw new Error('Set RETINUE_TEST_CHROMIUM to a Chromium build with DevTools Extensions.triggerAction support.', {cause:error});
    }
  };
  // Allow time for tab activation and the bridge's own 2.5 s reply timeout.
  async function expectEventually(read, expected) {
    const deadline = performance.now() + 6000;
    let value;
    do {
      value = await read();
      if (value === expected) return;
      await wait(50);
    } while (performance.now() < deadline);
    assert.equal(value, expected);
  }
  await expectEventually(() => worker.evaluate(() => chrome.action.onClicked.hasListeners()), true);
  const tradeTab = await worker.evaluate(async () => (await chrome.tabs.query({active:true, lastFocusedWindow:true}))[0].id);
  const badge = () => worker.evaluate(tradeTab => {
    return chrome.action.getBadgeText({tabId:tradeTab});
  },tradeTab);
  const expectBadge = text => expectEventually(badge, text);
  const append = (...ids) => page.evaluate(ids => {
    for (const [id, extra = ''] of ids) {
      const row = document.createElement('div');
      row.dataset.id = id;
      row.className = 'row ' + extra;
      document.querySelector('.resultset').append(row);
    }
  }, ids);
  await toggle();
  await expectBadge('ON');
  await worker.evaluate(() => {
    globalThis.observedListings = 0;
    chrome.runtime.onMessage.addListener(message => {
      if (message.count) globalThis.observedListings += message.count;
    });
  });
  const other = await worker.evaluate(async () => (await chrome.tabs.create({url:'about:blank', active:true})).id);
  assert.equal(await worker.evaluate(async id => (await chrome.tabs.get(id)).active, tradeTab), false);
  await append(['a'], ['b'], ['old'], ['a'], ['removed','gone'], ['currency','exchange']);
  // Background timers are throttled. Keep the tab inactive until it reports
  // additions. The service test independently verifies actual socket delivery.
  await expectEventually(() => worker.evaluate(() => globalThis.observedListings), 2);
  await worker.evaluate(id => chrome.tabs.remove(id), other);
  await page.bringToFront();
  await expectBadge('ON');
  await append(['b'], ['a']);
  await wait(350);
  await toggle();
  await expectBadge('');
  await append(['disabled']);
  await wait(350);
  await toggle();
  await expectBadge('ON');
  await page.evaluate(() => history.pushState(null, '', '/trade/search/poe2/Other/ABC123/live'));
  await append(['unrelated']);
  await expectBadge('');
  await toggle();
  await expectBadge('!');
  await page.goto('https://pathofexile2.com/trade/exchange/poe2/Trade%20League/ABC123/live');
  await toggle();
  await expectBadge('!');

  const url = 'https://pathofexile2.com/trade/search/poe2/Trade%20League/ABC123/live';
  await page.goto(url);
  await toggle();
  await expectBadge('ON');
  const reopened = await context.newPage();
  await page.close();
  await reopened.goto(url);
  const newBadge = () => worker.evaluate(async () => {
    const [tab] = await chrome.tabs.query({active:true, lastFocusedWindow:true});
    return chrome.action.getBadgeText({tabId:tab.id});
  });
  await expectEventually(newBadge, '');
  await reopened.evaluate(() => {
    document.querySelector('.resultset').insertAdjacentHTML('beforeend', '<div class="row" data-id="after-reopen"></div>');
  });
  await wait(350);
  assert.equal(await worker.evaluate(() => globalThis.observedListings), 2);
} finally {
  await context?.close();
  await rm(temp, {recursive:true, force:true});
}
