import {test} from 'node:test';
import assert from 'node:assert/strict';
import {moduleTree} from '../cpp-source.mjs';
import {cppPages, exportsOf} from '../cpp-symbols.mjs';
import {root} from '../paths.mjs';
import {publicFiles} from '../public-files.mjs';

test('module syntax preserves source locations, access and declaration boundaries', () => {
  const unit = moduleTree(`export module sample;
export import :api;
namespace app {
  int private_data;
  /// Open a new item.
  export int open(int id) { return 1; }
}
export namespace app::ui {
  namespace detail { struct Private {}; }
  class Editor {
    int hidden;
  public:
    int& current() { return hidden; }
    void erase();
  };
  inline auto Row(Layout<Axis> style = {}) { return 1; }
}`);
  assert.deepEqual(unit.imports, [':api']);
  const items = exportsOf(unit, 'sample.cppm', (f, n) => f + ':' + n);
  assert.deepEqual(
    items.map((i) => i.qualified),
    ['app::open', 'app::ui::Editor', 'app::ui::Row'],
  );
  assert.equal(items[0].description, 'Open a new item.');
  assert.equal(items[0].source, 'sample.cppm:6');
  assert.equal(items[0].signature, 'int open(int id);');
  assert.deepEqual(
    items[1].members.map((i) => i.name),
    ['current', 'erase'],
  );
  assert.equal(items[2].role, 'function');
});

test('exported partitions belong to the importable module and overloads share one destination', async () => {
  const pages = await cppPages(root, publicFiles(), (f, line) => f + '#' + line, {});
  assert.ok(!pages.some((p) => p.title.includes(':') || p.title.endsWith('_p')));
  const ui = pages.find((p) => p.title === 'retinue.ui');
  const items = ui.groups.flatMap((g) => g.items);
  const symbol = (name) => pages.find((p) => p.qualified === 'retinue::ui::' + name);
  assert.match(symbol('Binding').source, /observation.cppm#/);
  assert.match(symbol('HorizontalAlignment').source, /program.cppm#/);
  assert.equal(symbol('Stack').role, 'struct');
  assert.equal(items.find((i) => i.name === 'VStack').role, 'function');
  const members = symbol('Text').groups.flatMap((g) => g.items);
  assert.ok(!members.some((i) => i.name === 'label_'));
  assert.equal(members.filter((i) => i.name === 'font').length, 1);
  assert.equal(members.find((i) => i.name === 'font').signature.match(/font\(/g).length, 2);
  assert.match(items.find((i) => i.name === 'Text').href, /retinue\.ui\/Text\/$/);
  assert.doesNotMatch(symbol('Canvas').signature, /clang::annotate/);
  const drawing = symbol('GraphicsContext').groups.flatMap((g) => g.items);
  assert.equal(drawing.find((i) => i.name === 'ResolvedText').role, 'struct');
  const draw = drawing.filter((i) => i.name === 'draw');
  assert.equal(draw.length, 1);
  for (const type of ['ResolvedText', 'paint::Asset', 'ImageResource']) {
    assert.ok(draw[0].signature.includes(type), type);
  }
  const image = symbol('Image').groups.flatMap((g) => g.items);
  for (const name of ['placeholder', 'resizable', 'scaledToFit', 'interpolation']) {
    assert.ok(image.some((i) => i.name === name), name);
  }
  assert.ok(pages.every((p) => p.groups.length || p.description));
  assert.equal(new Set(pages.map((p) => p.route)).size, pages.length);
});
