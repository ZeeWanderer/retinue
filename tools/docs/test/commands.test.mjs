import {test} from 'node:test';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {commands} from '../commands.mjs';
import {root} from '../paths.mjs';

const pages = await commands(root);
const byName = new Map(pages.map((page) => [page.path.join(' '), page]));

test('commands follow actual groups, inherited options and positional requirements', () => {
  assert.equal(byName.size, pages.length);
  for (const page of pages) {
    const flags = page.options.flatMap((o) => o.names);
    assert.equal(flags.length, new Set(flags).size);
    assert.ok(flags.includes('--help') && flags.includes('--json') && flags.includes('--socket'));
    if (page.path.length) assert.ok(byName.has(page.path.slice(0, -1).join(' ')));
  }
  const flags = (name) => byName.get(name).options.flatMap((o) => o.names);
  for (const game of ['poe2', 'warframe']) {
    assert.match(byName.get(game + ' overlay').help, /show\|hide$/);
    assert.ok(byName.has(game + ' doctor'));
  }
  assert.ok(byName.get('paths').help.endsWith(' [application]'));
  assert.deepEqual(pages.filter(page => page.path[0] === 'arc' && page.path.length > 1).map(page => page.path[1]), ['status']);
  assert.ok(flags('warframe query').includes('--lang'));
  assert.ok(flags('warframe watch').includes('--lang'));
  for (const game of ['poe2', 'warframe']) {
    assert.ok(flags(game + ' steam install').includes('--account'));
    assert.ok(flags(game + ' steam install').includes('--dry-run'));
    assert.ok(flags(game + ' steam restore').includes('--dry-run'));
    assert.ok(!flags(game + ' steam restore').includes('--account'));
  }
  assert.ok(byName.get('warframe query').help.endsWith(' [dataset] [filter]'));
  for (const flag of ['--exports-dir', '--knowledge-dir']) {
    assert.ok(flags('mcp').includes(flag));
    assert.ok(flags('warframe query').includes(flag));
    assert.ok(!flags('warframe player').includes(flag));
  }
  for (const flag of ['--export-file', '--include-excluded']) {
    assert.ok(flags('warframe query').includes(flag));
    assert.ok(!flags('mcp').includes(flag));
  }
  assert.ok(byName.get('warframe watch').help.endsWith(' dataset[:filter]...'));
  const config = byName.get('warframe forma-plan').options.find((o) => o.names.includes('--config'));
  assert.equal(config.value, 'file...');
  for (const word of ['forma-plan', 'visualize']) {
    assert.ok(flags('warframe ' + word).includes('--svg'));
    assert.ok(flags('warframe ' + word).includes('--open'));
  }
  assert.ok(!flags('warframe visualize').includes('--config'));
  assert.ok(byName.get('warframe visualize').help.endsWith(' file'));
  assert.equal(byName.get('warframe watch').options.find((o) => o.names.includes('--interval')).defaultValue, '60');
  assert.match(
    byName.get('warframe query').options.find((o) => o.names.includes('filter')).description,
    /field=null/,
  );
  for (const word of ['query', 'player', 'circuit']) assert.ok(flags('warframe ' + word).includes('--order'));
  assert.ok(flags('warframe notifications').includes('--watch'));
  for (const flag of ['--watch', '--seconds', '--stop']) assert.ok(flags('warframe collectors').includes(flag));
  assert.ok(flags('poe2 events').includes('-w'));
  assert.ok(!flags('warframe notifications off').includes('--watch'));
  assert.ok(flags('warframe notifications persistent').includes('--if-revision'));
  assert.ok(!flags('warframe status').includes('--if-revision'));
});

const cli = process.env.RETINUE_TEST_CLI;
test('reference agrees with the built parser in both directions', {skip: !cli}, () => {
  const pending = [''];
  const found = new Set();
  while (pending.length) {
    const name = pending.shift();
    const page = byName.get(name);
    assert.ok(page, 'No reference for retinue ' + name);
    assert.ok(!found.has(name));
    found.add(name);
    const help = execFileSync(cli, [...page.path, '--help'], {encoding: 'utf8', timeout: 10000});
    const words = help.replace(/\s+/g, ' ');
    assert.ok(words.includes(page.summary), name + ': ' + page.summary);
    const flags = [...help.matchAll(/^      ((?:-[A-Za-z], )?--[\w-]+)/gm)].flatMap((m) => m[1].split(', '));
    assert.deepEqual(
      page.options
        .flatMap((o) => o.names)
        .filter((o) => o.startsWith('-'))
        .sort(),
      flags.sort(),
      name,
    );
    for (const item of page.options) {
      if (item.positional) {
        const argument = item.required ? item.names[0] : '[' + item.names[0] + ']';
        assert.ok(words.split(' ').includes(argument), name + ': ' + argument);
      }
      assert.ok(words.includes(item.description), name + ': ' + item.description);
    }
    if (help.includes('Commands and options:'))
      for (const [, key] of help.matchAll(/^      ([a-z][a-z0-9-]+) {2,}\S/gm))
        pending.push([name, key].filter(Boolean).join(' '));
  }
  assert.deepEqual(found, new Set(byName.keys()));
});
