import {test} from 'node:test';
import assert from 'node:assert/strict';
import {guideLinks, topicLinks, unresolvedReferences} from '../guide-links.mjs';
import {topic, guideDefinitions} from '../markdown.mjs';
import {prose} from '../reference.mjs';
import {url} from '../paths.mjs';

const host = (app) => ({
  kind: 'C++',
  role: 'module',
  title: app + '.host',
  moduleFiles: ['src/' + app + '/host.cppm'],
  route: 'reference/cpp/' + app + '.host/index.html',
  groups: [],
});
const owner = {
  kind: 'C++',
  role: 'class',
  title: 'Window',
  qualified: 'one::host::Window',
  route: 'reference/cpp/one.host/Window.html',
  groups: [
    {
      items: [
        {
          name: 'close',
          qualified: 'one::host::Window::close',
          role: 'function',
          anchor: 'one.host.Window.close',
        },
      ],
    },
  ],
};
const files = new Set([...host('one').moduleFiles, ...host('two').moduleFiles, 'scripts/fixture.py']);
const lookup = guideLinks([host('one'), host('two'), owner], files, (f) => 'source/' + f);

test('an article can use its module vocabulary without guessing in unrelated guides', () => {
  const entry = {...owner, module: 'one.host', name: 'Window'};
  const other = {...entry, module: 'other.host', qualified: 'other::Window', route: 'reference/cpp/other.host/Window.html'};
  const resolve = guideLinks([entry, other], new Set(), () => undefined);
  assert.equal(resolve('Window'), undefined);
  assert.equal(resolve('Window', {module: 'one.host'}), url(owner.route));
});

test('guide links use real module and member identity', () => {
  assert.equal(lookup('src/one/host.cppm'), url(host('one').route));
  assert.equal(lookup('host.cppm'), undefined);
  assert.equal(lookup('one.host'), url(host('one').route));
  assert.equal(lookup('Window::close()'), url(owner.route) + '#one.host.Window.close');
  assert.equal(lookup('close()', owner), url(owner.route) + '#one.host.Window.close');
  assert.equal(lookup('scripts/fixture.py'), 'source/scripts/fixture.py');
  assert.match(
    prose('Use `close()`.', {}, (code) => lookup(code, owner)),
    /href="[^"]+#one.host.Window.close"/,
  );
  const other = {...owner, qualified: 'two::Window', route: 'reference/cpp/two/Window.html', groups: []};
  const resolve = guideLinks([owner, other], [], () => undefined);
  assert.equal(resolve('Window'), undefined);
  assert.equal(resolve('one::host::Window'), url(owner.route));
  assert.deepEqual(
    unresolvedReferences(new Map([['guide.md', new Set(['Window', 'data'])]]), resolve.ambiguous),
    ['guide.md: Window'],
  );
});

test('guide imports are local; glossary, schema anchors and commands work across guides', () => {
  const md = '# Usage\n\n[term:Updates]: #changes\n[api:Canvas]: one::host::Window\n\n## Changes\n\n`Canvas`';
  const guide = {source: 'docs/window.md', route: 'guide', ...guideDefinitions(md)};
  const schema = {
    source: 'schemas/example.proto',
    route: 'reference/protocol/example',
    symbols: [
      ['app.State', 'appstate'],
      ['app.Window', 'appwindow'],
    ],
  };
  const links = topicLinks(
    lookup,
    [guide],
    [schema],
    [{path: ['warframe', 'doctor']}, {path: ['warframe', 'datasets'], options: [{positional: true}]}],
  );
  assert.equal(links.resolve('Canvas', guide.source), url(owner.route));
  assert.equal(links.resolve('Canvas', 'other.md'), undefined);
  assert.equal(links.resolve('Window', 'other.md'), url(owner.route));
  assert.equal(links.resolve('Updates', 'other.md'), url('guide/#changes'));
  assert.equal(links.resolve('app.State', 'other.md'), url('reference/protocol/example/#appstate'));
  assert.equal(
    links.resolve('retinue warframe doctor --json', 'other.md'),
    url('reference/cli/warframe/doctor/'),
  );
  assert.equal(
    links.resolve('retinue warframe datasets relics', 'other.md'),
    url('reference/cli/warframe/datasets/'),
  );
  assert.equal(links.resolve('retinue warframe doctor typo', 'other.md'), undefined);
  assert.equal(links.resolve('wfcli doctor --json', 'other.md'), undefined);
  assert.doesNotMatch(
    topic(
      md,
      guide.source,
      (v) => v,
      (c) => links.resolve(c, guide.source),
    ).body,
    /term:|api:/,
  );
  links.resolve('src/gone.cppm', 'other.md');
  assert.deepEqual(unresolvedReferences(links.missing), ['other.md: src/gone.cppm']);
  assert.throws(
    () => topicLinks(lookup, [{...guide, imports: [['Canvas', 'Missing']]}], [], []),
    /invalid reference import/,
  );
  assert.throws(
    () => topicLinks(lookup, [{...guide, terms: [['Window', '#changes']]}], [], []),
    /ambiguous shared term/,
  );
});

test('wire fields are addressable without claiming bare field names in unrelated guides', () => {
  const schema = {
    source: 'poe.proto',
    route: 'protocol/poe',
    symbols: [
      ['poe.Search.offset', 'poesearch-offset', 'Search.offset'],
      ['poe.Page.offset', 'poepage-offset', 'Page.offset'],
    ],
  };
  const guide = {
    source: 'trade.md',
    route: 'trade',
    imports: [['offset', 'poe.Page.offset']],
    terms: [['search_offset', 'poe.Search.offset']],
  };
  const {resolve} = topicLinks(lookup, [guide], [schema], []);
  assert.equal(resolve('offset', 'trade.md'), url('protocol/poe/#poepage-offset'));
  assert.equal(resolve('offset', 'other.md'), undefined);
  assert.equal(resolve('search_offset', 'other.md'), url('protocol/poe/#poesearch-offset'));
  assert.equal(resolve('Page.offset', 'other.md'), url('protocol/poe/#poepage-offset'));
  assert.throws(
    () => topicLinks(lookup, [{...guide, imports: [['offset', 'poe.Removed.offset']]}], [schema], []),
    /invalid reference import/,
  );
});

test('only prose code is linked; deliberate links, headings and examples survive', () => {
  const md =
    '# Title\n\n## `Window`\n\n`Window` [`Window`](elsewhere) `retinue doctor`\n\n```cpp\nWindow::close()\n```';
  const {body} = topic(md, 'doc.md', (v) => v, lookup);
  assert.equal(body.split(url(owner.route)).length - 1, 1);
  assert.match(body, /\[`Window`\]\(elsewhere\)/);
  assert.match(body, /## `Window`/);
  assert.match(body, /\nWindow::close\(\)\n/);
});
