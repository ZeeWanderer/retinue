import assert from 'node:assert/strict';
import test from 'node:test';
import {chromium} from 'playwright-core';

test('measurement summaries fit the pane and session details survive resizing', async () => {
  const browser = await chromium.launch({executablePath:process.env.RETINUE_TEST_CHROMIUM});
  try {
    const page = await browser.newPage({viewport: {width: 1920, height: 900}});
    await page.goto(new URL('research/benchmarks/', process.env.DOCS_URL ?? 'http://127.0.0.1:4321/retinue/').href);
    const toggle = page.getByRole('button', {name: /^Details for session /}).first();
    await toggle.waitFor();
    for (const axis of ['time', 'session']) {
      await page.locator('select[name="axis"]').selectOption(axis);
      const plot = page.locator('.plot');
      const controls = plot.getByRole('button');
      assert.ok(await controls.count() > 0);
      assert.ok(await plot.locator('.candle-wicks line').count() > 0);
      assert.equal(await plot.locator('.candle-closes path').count(), await controls.count());
      if (await controls.count() === 1) {
        assert.equal(await plot.locator('.candle-bodies line').count(), 0);
      }
      await controls.first().focus();
      assert.equal(await page.locator('.reading').textContent(), await controls.first().getAttribute('aria-label'));
      await page.keyboard.press('End');
      assert.equal(await page.locator('.reading').textContent(), await controls.last().getAttribute('aria-label'));
      assert.match(await page.locator('.reading').textContent(), /Open .*High .*Low .*Close /);
    }
    const detail = page.locator('#' + await toggle.getAttribute('aria-controls'));
    await toggle.focus();
    await page.keyboard.press('Enter');
    for (const width of [1920, 1440, 1140, 1024, 768, 390, 320]) {
      await page.setViewportSize({width, height: 900});
      await page.waitForFunction(() => {
        const plot = document.querySelector('.plot');
        return Number(plot.querySelector('svg')?.getAttribute('width')) === Math.round(plot.getBoundingClientRect().width);
      });
      assert.equal(await toggle.getAttribute('aria-expanded'), 'true');
      assert.ok(await detail.isVisible());
      assert.equal(await detail.getByRole('link').count(), 2);
      assert.ok(await detail.getByText('Middle 50%', {exact: true}).isVisible());
      assert.ok(await detail.getByText('Min–max', {exact: true}).isVisible());
      const dimensions = await page.evaluate(() => {
        const pane = document.querySelector('.main-pane');
        const scroll = document.querySelector('.measurements');
        const row = document.querySelector('tbody tr');
        return {gutter: pane.clientWidth - scroll.clientWidth, overflow: scroll.scrollWidth - scroll.clientWidth,
          pageOverflow: document.documentElement.scrollWidth - innerWidth, rowHeight: row.offsetHeight};
      });
      assert.ok(dimensions.gutter <= 64, 'unused pane at ' + width);
      assert.ok(dimensions.overflow <= 1 && dimensions.pageOverflow <= 1, JSON.stringify({width, ...dimensions}));
      assert.ok(dimensions.rowHeight < 90, 'squeezed session row at ' + width);
    }
    await page.keyboard.press('Space');
    assert.ok(await detail.isHidden());
    const suite = page.locator('select[name="suite"]');
    const names = await suite.locator('option').allTextContents();
    if (names.some(name => name.startsWith('C++'))) {
      assert.equal(await suite.inputValue(), 'desktop-frames');
      const workload = await page.locator('select[name=workload] option:checked').textContent();
      assert.match(workload, /^foundry · /);
      assert.ok((await page.locator('#history [role=status]').textContent()).includes(workload));
      assert.ok(await detail.getByText('Worker threads', {exact: true}).count());
      assert.ok(await detail.getByText('Items', {exact: true}).count());
    }
    assert.ok(names.includes('Legacy Rust · gui-foundry'));
    await suite.selectOption('gui-foundry');
    await page.waitForSelector('.candle-bodies line', {state: 'attached'});
    assert.match(await page.locator('.suite-description').textContent(), /Legacy Rust/);
    await page.reload();
    await page.waitForSelector('.candle-bodies line', {state: 'attached'});
    assert.equal(await suite.inputValue(), 'gui-foundry');
  } finally {
    await browser.close();
  }
});
