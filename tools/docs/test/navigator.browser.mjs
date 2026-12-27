import assert from 'node:assert/strict';
import test from 'node:test';
import {chromium} from 'playwright-core';

test('navigate from a guide to an exported declaration without changing the tree', async () => {
  const browser = await chromium.launch({executablePath: process.env.RETINUE_TEST_CHROMIUM});
  try {
    const page = await browser.newPage();
    const base = process.env.DOCS_URL ?? 'http://127.0.0.1:4321/retinue/';
    await page.goto(new URL('ui/first-view/', base).href);
    const rail = page.getByRole('navigation', {name: 'Documentation contents'});
    const roots = () =>
      rail
        .locator(':scope > ul > li > a, :scope > ul > li > details > summary, :scope > ul > .outline-marker')
        .allTextContents();
    const initial = await roots();
    assert.ok(initial.length > 5);
    await page.locator('main a[href$="/retinue.ui/VStack/"]').first().click();
    await page.waitForURL('**/retinue.ui/VStack/');
    assert.match(await page.locator('.discussion').textContent(), /\.spacing/);
    assert.deepEqual(await roots(), initial);
    await rail.locator('a[href$="/retinue.ui/Text/"]').first().click();
    await page.waitForURL('**/retinue.ui/Text/');
    assert.deepEqual(await roots(), initial);
    assert.ok(await rail.getByRole('link', {name: 'Build a view'}).isVisible());
    await page
      .getByRole('navigation', {name: 'Breadcrumbs'})
      .getByRole('link', {name: 'retinue.ui', exact: true})
      .click();
    await page.waitForURL('**/retinue.ui/');
    assert.deepEqual(await roots(), initial);
    const daemon = rail.getByRole('link', {name: 'Daemon', exact: true});
    await daemon.locator('..').click({position: {x: 4, y: 9}});
    await rail.getByRole('link', {name: 'retinue.daemon.runtime', exact: true}).click();
    await page.waitForURL('**/retinue.daemon.runtime/');
    assert.deepEqual(await roots(), initial);
    assert.equal(await rail.locator('[aria-current=page]').count(), 1);
    await page.goto(new URL('developer/ui-drawing/', base).href);
    await page.locator('main a[href$="/retinue.ui/Canvas/"]').first().click();
    await page.waitForURL('**/retinue.ui/Canvas/');
    assert.match(await page.locator('.discussion').textContent(), /context\.resolve/);
    await page.locator('.discussion a[href$="/GraphicsContext/"]').first().click();
    await page.locator('.discussion a[href$="#retinue.ui.GraphicsContext.resolve"]').click();
    assert.equal(await page.locator('dt:target').count(), 1);
    assert.deepEqual(await roots(), initial);
    await page.setViewportSize({width: 390, height: 820});
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  } finally {
    await browser.close();
  }
});
