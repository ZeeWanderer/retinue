import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {mkdtempSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {load} from 'cheerio';
import {topic, linkResolver} from '../markdown.mjs';
import {protocolPages} from '../protocol.mjs';
import {root, basePath} from '../paths.mjs';
import {prose} from '../reference.mjs';
import {publicFiles} from '../public-files.mjs';
import {route} from '../prepare.mjs';
import {navigationErrors, hasAnchor} from '../check.mjs';
import {relatedAPI, relatedTopics} from '../catalog.mjs';
import {outline, navigator} from '../navigation.mjs';

test('research documentation is publishable while raw evidence remains ignored', () => {
  const ignored = (file) =>
    spawnSync('git', ['check-ignore', '--no-index', file], {cwd: root, encoding: 'utf8'});
  assert.equal(ignored('docs/research/index.md').status, 1);
  assert.equal(ignored('research/capture.bin').status, 0);
});

test('declared shortcuts link; unresolved prose does not invent a target', () => {
  assert.match(
    prose('Read [State].', {State: '/retinue/reference/state/'}),
    /href="\/retinue\/reference\/state\/"/,
  );
  assert.doesNotMatch(prose('Read [Foreign](missing-type).'), /href=/);
});

test('public repository links must resolve even if the target is outside the usual ignore directories', () => {
  const resolve = linkResolver(new Map(), {
    base: '/',
    assets: new Set(),
    repository: 'https://example.org',
    ref: 'abc',
    published: new Set(['src/ok.cppm']),
  });
  assert.match(resolve('../src/ok.cppm', 'docs/topic.md'), /src\/ok.cppm$/);
  assert.throws(() => resolve('../dev/local.log', 'docs/topic.md'), /Not a public repository path/);
});

test('publishing excludes untracked drafts while previews still exclude ignored evidence', (t) => {
  const dir = mkdtempSync(join(tmpdir(), 'retinue-doc-files-'));
  t.after(() => rmSync(dir, {recursive: true, force: true}));
  assert.equal(spawnSync('git', ['init', '-q'], {cwd: dir}).status, 0);
  for (const [name, body] of [
    ['.gitignore', 'secret.log\n'],
    ['published.cppm', ''],
    ['draft.cppm', ''],
    ['secret.log', ''],
  ])
    writeFileSync(join(dir, name), body);
  assert.equal(spawnSync('git', ['add', '.gitignore', 'published.cppm'], {cwd: dir}).status, 0);
  assert.deepEqual([...publicFiles(dir, true)].sort(), ['.gitignore', 'published.cppm']);
  assert.deepEqual([...publicFiles(dir, false)].sort(), ['.gitignore', 'draft.cppm', 'published.cppm']);
});

test('navigation validation rejects empty groups and unlinked topics', () => {
  const $ = load(`<nav id="starlight__sidebar"><a href="${basePath}">Overview</a>
    <details><summary>Development</summary><ul></ul></details></nav>`);
  assert.deepEqual(navigationErrors($, [{route: ''}, {route: 'developer/testing'}]), [
    'Empty sidebar group: Development',
    `Missing sidebar link: ${basePath}developer/testing/`,
  ]);
  assert.deepEqual(navigationErrors(load('<main>Overview</main>'), []), ['Missing documentation sidebar']);
});

test('navigation validation accepts collapsed nested links and a separate search page', () => {
  const $ = load(`<nav id="starlight__sidebar"><a href="${basePath}">Overview</a>
    <details><summary>Reference</summary><ul><li><details><summary>CLI</summary>
      <a href="${basePath}reference/cli/">Commands</a>
    </details></li></ul></details></nav>`);
  assert.deepEqual(navigationErrors($, [{route: ''}, {route: 'reference/cli'}, {route: 'search'}]), []);
});

test('topic index routes match the static site directory routes', () => {
  assert.equal(route('docs/index.md'), '');
  assert.equal(route('README.md'), '');
  assert.equal(route('docs/installation.md'), 'guides/installation');
  assert.equal(route('docs/research/index.md'), 'research');
  assert.equal(route('docs/DEVELOPER.md'), 'developer');
  assert.equal(route('docs/developer/ui-sdk.md'), 'developer/ui-sdk');
  assert.equal(route('docs/ui/state.md'), 'ui/state');
  assert.equal(route('tools/benchmarks/README.md'), 'developer/benchmarks');
});

test('Markdown conversion preserves code while resolving real links and images', () => {
  const resolve = linkResolver(
    new Map([
      ['docs/gui.md', 'guides/gui'],
      ['docs/index.md', ''],
    ]),
    {
      base: '/retinue/',
      repository: 'https://github.com/owner/repo',
      ref: 'abc',
      assets: new Set(['docs/images/gui.webp']),
    },
  );
  const result = topic(
    '# Example\n\n[GUI](gui.md#capture)\n\n[Home](index.md)\n\n![GUI](images/gui.webp)\n\n`[not a link](gui.md)`\n\n<img src="images/gui.webp" width="200">',
    'docs/test.md',
    resolve,
  );
  assert.equal(result.title, 'Example');
  assert.match(result.body, /\/retinue\/guides\/gui\/#capture/);
  assert.match(result.body, /\[Home\]\(\/retinue\/\)/);
  assert.match(result.body, /`\[not a link\]\(gui.md\)`/);
  assert.match(result.body, /src="\/retinue\/docs\/images\/gui.webp"/);
  assert.equal(
    resolve('../src/file.cppm', 'docs/test.md'),
    'https://github.com/owner/repo/blob/abc/src/file.cppm',
  );
  assert.throws(() => resolve('../research/capture.bin', 'docs/test.md'), /Unpublished evidence/);
  assert.equal(
    resolve('https://zeewanderer.github.io/retinue/ui/state/#bindings', 'docs/test.md'),
    '/retinue/ui/state/#bindings',
  );
});

test('Protobuf reflection keeps field numbers, oneofs and cross-schema type links', async () => {
  const pages = await protocolPages(root, (route) => '/retinue/' + route);
  assert.equal(pages.length, 11);
  const envelope = pages.find((page) => page.title === 'service.proto');
  assert.match(
    envelope.body,
    /id="retinuelocalv1request-watch_fissures"><code>watch_fissures<\/code><\/span> \| 17 \|/,
  );
  assert.ok(
    envelope.symbols.some(
      ([name, , short]) => name === 'retinue.local.v1.Request.id' && short === 'Request.id',
    ),
  );
  assert.match(envelope.body, /oneof operation/);
  assert.match(envelope.body, /reference\/protocol\/poe2\/trade\/#retinuelocalv1traderequest/);
  assert.match(envelope.body, /reference\/protocol\/warframe\/world\/#retinuelocalv1watchfissures/);
  const game = pages.find((page) => page.title === 'warframe/world.proto');
  assert.match(game.body, /\| optional \|/);
});

test('guide and API relationships keep navigation in its subsystem', () => {
  assert(
    relatedAPI('ui/state').some((link) => link.link === basePath + 'reference/cpp/retinue.ui/Observable/'),
  );
  assert(
    relatedTopics('reference/cpp/retinue.ui/Observable.html').some(
      (link) => link.link === basePath + 'ui/state/',
    ),
  );
  const nav = navigator(outline([], []));
  assert.equal(nav.breadcrumbs(basePath + 'ui/state/')[0].link, basePath + 'developer/ui-sdk/');
  assert.equal(nav.breadcrumbs(basePath + 'developer/health/')[0].label, 'Daemon');
});

test('anchor checks handle source ranges and escaped implementation IDs', () => {
  const ids = new Set(['1', '8', 'impl%3CFoo%3E']);
  assert(hasAnchor(ids, '#1-8'));
  assert(hasAnchor(ids, '#impl%3CFoo%3E'));
  assert(!hasAnchor(ids, '#1-9'));
  assert(!hasAnchor(ids, '#missing'));
});
