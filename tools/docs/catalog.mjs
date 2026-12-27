import {url} from './paths.mjs';

const page = (label, route) => ({label, link: url(route + (route && !route.endsWith('.html') ? '/' : ''))});
const section = (label, ...items) => [{marker: label}, ...items];
const collection = (landing, ...items) => ({...landing, items});
const ref = (name) => page(name, 'reference/cpp/' + name + '/index.html');

const categories = [
  ['Interface', /^retinue\.(ui|layout|surface)\b/],
  ['Rendering', /^retinue\.(damage|geometry|pixels|raster|scene|compute|media)$/],
  ['Contracts', /^retinue\.(connection|datasets|operations|protocol|player)\b/],
  ['Daemon', /^retinue\.daemon\b/],
  ['Command line', /^retinue\.(cli|arguments|completion|tools)\b/],
  ['Inspect', /^retinue\.inspect\b/],
  ['Warframe', /^retinue\.(wf|warframe)\b/],
  ['Desktop', /^retinue\.wfgui\b/],
  ['Path of Exile 2', /^retinue\.poe2\b/],
  ['Shared runtime', /^retinue\./],
];
export const category = (name) => categories.find(([, pattern]) => pattern.test(name))?.[0];
const modules = (category) => [{marker: 'C++ modules'}, {category}];
export const sidebar = [
  page('Documentation', ''),
  ...section(
    'Using Retinue',
    page('Install and connect', 'guides/installation'),
    collection(
      page('Commands and diagnostics', 'guides/cli'),
      page('Queries and watches', 'guides/query'),
      page('Daemon service', 'guides/daemon'),
      page('MCP integration', 'guides/mcp'),
      page('Inspect games', 'guides/wfinspect'),
      collection(page('Command reference', 'reference/cli'), {autogenerate: {directory: 'reference/cli'}}),
    ),
  ),
  ...section(
    'Games',
    collection(
      page('Warframe', 'guides/companion'),
      page('Desktop app', 'guides/gui'),
      page('Forma planning', 'guides/forma-plan'),
      page('Build calculator', 'guides/build-stats'),
    ),
    page('Path of Exile 2', 'guides/poe2'),
    page('ARC Raiders', 'guides/arc'),
  ),

  ...section(
    'Frameworks and services',
    collection(
      page('Interface', 'developer/ui-sdk'),
      page('Build a view', 'ui/first-view'),
      page('Views and identity', 'ui/views'),
      page('State and bindings', 'ui/state'),
      page('Inherited environment', 'ui/environment'),
      page('Layout', 'developer/declarative-layout'),
      page('Text, images and drawing', 'developer/ui-drawing'),
      page('Animation and clocks', 'ui/animation'),
      page('Input and focus', 'ui/input'),
      page('Window and overlay hosts', 'ui/hosts'),
      ...modules('Interface'),
    ),
    collection(
      page('Rendering', 'developer/render-pipeline'),
      page('Resources and residency', 'developer/render-residency'),
      page('Invalidation', 'developer/ui-invalidation'),
      page('Relocation and repair', 'developer/render-relocate'),
      page('Blend2D reference tools', 'developer/rendering-reference'),
      ...modules('Rendering'),
    ),
    collection(
      page('Daemon', 'developer/daemon'),
      page('Health reporting', 'developer/health'),
      page('Query implementation', 'developer/query-language'),
      page('Assets', 'developer/assets'),
      ...modules('Daemon'),
    ),
    collection(page('Command line', 'developer/cli'), ...modules('Command line')),
    collection(
      page('Wire protocol', 'developer/shared_utilities'),
      ...section('Schemas', {autogenerate: {directory: 'reference/protocol'}}),
      ...modules('Contracts'),
    ),
    collection(
      page('Shared runtime', 'developer/companion'),
      page('Overlay implementation', 'developer/overlay-rendering'),
      ...modules('Shared runtime'),
    ),
    collection(page('Inspect', 'developer/tools'), ...modules('Inspect')),
  ),
  ...section(
    'Game integrations',
    collection(
      page('Warframe data', 'developer/knowledge'),
      page('Player inventory', 'developer/player-data'),
      page('World state', 'developer/worldstate'),
      page('Data sources', 'guides/data-sources'),
      page('Canonical entities', 'developer/entities'),
      page('Public exports', 'developer/exports'),
      page('Forma solver', 'developer/forma_plan'),
      ...modules('Warframe'),
    ),
    collection(
      page('Desktop app internals', 'developer/native-ui'),
      page('Source organization', 'developer/gui-organization'),
      ...modules('Desktop'),
    ),
    collection(
      page('Path of Exile 2 overlays', 'developer/companion-presentation'),
      ...modules('Path of Exile 2'),
    ),
  ),
  ...section(
    'Project',
    collection(
      page('Contributing', 'developer'),
      page('System architecture', 'developer/structure'),
      page('Build workflows', 'developer/workflows'),
      page('Testing', 'developer/testing'),
      page('Adding features', 'developer/adding_features'),
      page('UI previews', 'developer/ui-previews'),
      page('Documentation authoring', 'developer/documentation'),
    ),
    collection(
      page('Performance history', 'research/benchmarks'),
      page('Benchmark workflows', 'developer/benchmarks'),
      page('Profile and measure', 'developer/profiling'),
    ),
    page('API catalog', 'reference'),
    collection(
      page('Research', 'research'),
      page('Native analysis tools', 'research/native-analysis'),
      page('Warframe provider data flow', 'research/overwolf-alecaframe-overlay-research'),
      page('AlecaFrame overlay catalog', 'research/alecaframe-overlay-catalog'),
      page('WFCD parser audit', 'research/wfcd-parser-audit'),
      page('Blend2D findings', 'research/blend2d-issues'),
    ),
  ),
];

const relations = [
  ['developer/ui-sdk', 'Interface', ['ui', 'ui.dialect']],
  ['ui/first-view', 'Build a view', ['ui/VStack', 'ui/Text', 'ui/Button']],
  ['ui/views', 'Views and identity', ['ui/View', 'ui/ForEach', 'ui']],
  ['ui/state', 'State and bindings', ['ui/Observable', 'ui/Binding']],
  ['ui/environment', 'Inherited environment', ['ui']],
  [
    'developer/declarative-layout',
    'Layout',
    ['layout', 'ui/HStack', 'ui/VStack', 'ui/ZStack', 'ui/ScrollView', 'ui/LazyVGrid', 'ui/FittingLayout'],
  ],
  ['developer/ui-drawing', 'Text, images and drawing', ['ui/Text', 'ui/Image', 'ui/Canvas', 'ui/GraphicsContext', 'scene/Recorder']],
  ['ui/animation', 'Animation and clocks', ['ui/TimelineView', 'ui/withAnimation', 'ui/Animation', 'ui/Transition', 'ui/Animatable']],
  ['developer/ui-invalidation', 'Invalidation', ['ui/Body', 'ui/Instruction', 'ui/Constraint', 'ui/Drawing']],
  ['ui/input', 'Input and focus', ['ui/FocusState', 'ui/TextField', 'ui/Toggle', 'ui/Picker', 'surface/Interaction']],
  ['ui/hosts', 'Window and overlay hosts', ['surface', 'surface/Surface', 'wayland', 'ui/WindowGroup', 'ui/Window', 'ui/WindowStack', 'ui/Popover']],
  ['developer/render-pipeline', 'Render pipeline', ['compute', 'compute/Graph', 'raster', 'scene', 'surface/Frame', 'pixels']],
  ['developer/render-relocate', 'Relocation and repair', ['damage', 'raster', 'raster/Output', 'raster/Buffer']],
  ['developer/render-residency', 'Resources and residency', ['media', 'artwork']],
  ['developer/companion', 'Shared runtime', ['game', 'launch', 'wf.host', 'poe2.companion.host']],
  ['developer/native-ui', 'Desktop app internals', ['wfgui.app', 'wfgui.shell.navigation']],
  ['guides/wfinspect', 'Inspect games', ['inspect.commands', 'inspect.compatibility']],
  ['developer/player-data', 'Player inventory', ['warframe.player', 'player.archive', 'wf.inventory']],
  ['guides/poe2', 'Path of Exile 2', ['poe2.companion.workspace', 'poe2.companion.presentation']],
  [
    'developer/daemon',
    'Daemon lifecycle',
    ['daemon.runtime', 'daemon.activation', 'daemon.generation', 'daemon.jobs', 'daemon.jobs/Jobs'],
  ],
  ['developer/shared_utilities', 'Wire protocol', ['operations', 'operations/Request', 'operations/Response', 'connection/Connection', 'protocol.common']],
  ['developer/query-language', 'Query implementation', ['datasets', 'daemon.query']],
  ['developer/cli', 'Command line', ['arguments', 'cli.doctor', 'cli.mcp']],
];

function reference(key) {
  const [name, member] = key.split('/');
  return member
    ? page(member, 'reference/cpp/retinue.' + name + '/' + member + '.html')
    : ref('retinue.' + name);
}

export function relatedAPI(route) {
  return relations.filter(([guide]) => guide === route).flatMap(([, , names]) => names.map(reference));
}
export function relatedTopics(route) {
  const result = relations
    .filter(([, , names]) => names.some((name) => reference(name).link === url(route)))
    .map(([guide, label]) => page(label, guide));
  const owner = category(route.split('/')[2]);
  const group = sidebar.find((item) => item.items?.some((child) => child.category === owner));
  if (group && !result.some((item) => item.link === group.link))
    result.push({label: group.label, link: group.link});
  return result;
}
