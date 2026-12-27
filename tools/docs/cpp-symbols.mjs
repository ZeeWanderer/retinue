import {sourceTree, children, all} from './cpp-source.mjs';
import {url} from './paths.mjs';

const types = {
  class_specifier: 'class',
  struct_specifier: 'struct',
  enum_specifier: 'enum',
  alias_declaration: 'alias',
  concept_definition: 'concept',
  enumerator: 'enumerator',
};
const headings = {
  class: 'Classes',
  struct: 'Structures',
  enum: 'Enumerations',
  alias: 'Type aliases',
  concept: 'Concepts',
  function: 'Functions',
  value: 'Values',
  field: 'Fields',
  enumerator: 'Cases',
};

function declaration(node, next) {
  let definition = node;
  while (definition.kind() === 'template_declaration') definition = children(definition).at(-1);
  // A nested type is wrapped in a field declaration even when it declares no field.
  if (definition.kind() === 'field_declaration' && !definition.field('declarator')) {
    const nested = definition.field('type');
    if (nested && types[nested.kind()]) definition = nested;
  }
  const kind = definition.kind();
  let role = types[kind];
  let name = definition.field('name');
  if (!role) {
    if (!['declaration', 'field_declaration', 'function_definition'].includes(kind)) return;
    let declarator = definition.field('declarator');
    if (!declarator) return;
    // The grammar can parse an argument with "= {}" as direct initialization.
    let callable = next?.kind() === 'compound_statement';
    while (declarator.field('declarator') || declarator.kind() === 'reference_declarator') {
      callable ||= declarator.kind() === 'function_declarator';
      declarator = declarator.field('declarator') ?? children(declarator).at(-1);
    }
    if (declarator.kind() === 'parenthesized_declarator') {
      declarator = declarator.find({rule: {kind: 'field_identifier'}}) ?? declarator;
      callable = false;
    }
    if (declarator.kind() === 'qualified_identifier') return; // out-of-class definition
    name = declarator;
    role = callable ? 'function' : kind === 'field_declaration' ? 'field' : 'value';
  }
  if (!name) return;
  const body = definition.field('body');
  const boundary = children(definition).find((n) => n.kind() === 'field_initializer_list') ?? body;
  const raw = node.text();
  const prefix = boundary ? raw.slice(0, boundary.range().start.index - node.range().start.index) : raw;
  const signature =
    prefix
      .trim()
      .replace(/\[\[clang::annotate\("retinue",\s*dialect::Role::\w+\)\]\]\s*/g, '')
      .replace(/\n[ \t]+/g, '\n')
      .replace(/;$/, '') + (['class', 'struct', 'enum', 'enumerator'].includes(role) ? '' : ';');
  return {name: name.text(), role, signature, body};
}

function declarations(scope, prefix, file, source, isClass = false, exports) {
  let visible = !isClass;
  const items = [],
    nodes = scope.children().filter((n) => n.isNamed());
  let comments = [];
  for (const [i, node] of nodes.entries()) {
    if (node.kind() === 'comment' && node.text().startsWith('///')) {
      comments.push(node.text().slice(3).trimStart());
      continue;
    }
    const description = comments.join('\n');
    comments = [];
    if (node.kind() === 'access_specifier') visible = node.text() === 'public';
    if (!visible) continue;
    const restricted = exports && !exports.has(node.range().start.line);
    if (node.kind() === 'namespace_definition') {
      const name = node.field('name')?.text();
      if (name && !name.split('::').includes('detail'))
        items.push(
          ...declarations(
            node.field('body'),
            prefix + name + '::',
            file,
            source,
            false,
            restricted ? exports : undefined,
          ),
        );
      continue;
    }
    if (restricted) continue;
    const decl = declaration(node, nodes[i + 1]);
    if (!decl) continue;
    const {name, role, body, signature} = decl;
    const qualified = prefix + name;
    const members =
      body && ['class', 'struct', 'enum'].includes(role)
        ? declarations(body, qualified + '::', file, source, role === 'class')
        : [];
    const item = {
      name,
      qualified,
      role,
      signature,
      description,
      members,
      source: source(file, node.range().start.line + 1),
    };
    items.push(item);
    if (role === 'field') {
      // Multiple names may share one field declaration and source line.
      for (const field of children(node).filter((n) => n.kind() === 'field_identifier' && n.text() !== name))
        items.push({...item, name: field.text(), qualified: prefix + field.text()});
    }
  }
  return items;
}

export function exportsOf(unit, file, source) {
  return declarations(unit.tree, '', file, source, false, unit.exports);
}

function combine(items) {
  return [...Map.groupBy(items, (d) => d.qualified)].map(([qualified, group]) => {
    const first = group.find((item) => item.members.length) ?? group[0];
    const signature = [...new Set(group.map((item) => item.signature))].join('\n');
    const anchor = qualified.replaceAll('::', '.');
    const description = group.find((item) => item.description)?.description;
    return {...first, signature, anchor, description, members: combine(group.flatMap((item) => item.members))};
  });
}

function grouped(items, owner) {
  const heading = (item) => {
    if (owner && item.role === 'function') {
      if (item.name === owner.name) return 'Constructors';
      return item.name.startsWith('operator') ? 'Operators' : 'Methods';
    }
    return headings[item.role];
  };
  return [...Map.groupBy(items, heading)].map(([title, items]) => ({
    title,
    items: items.sort((a, b) => a.name.localeCompare(b.name)),
  }));
}

function memberGroups(item, topics) {
  const remaining = [...item.members];
  const groups = [];
  for (const [title, entries] of Object.entries(topics ?? {})) {
    const items = [];
    for (const [name, description] of Object.entries(entries)) {
      const i = remaining.findIndex((member) => member.name === name);
      if (i < 0 || !description) throw Error('Invalid member ' + item.qualified + '::' + name);
      const [member] = remaining.splice(i, 1);
      items.push({...member, description});
    }
    groups.push({title, items});
  }
  return [...groups, ...grouped(remaining, item)];
}

export async function cppPages(root, files, source, topics) {
  const units = new Map(),
    pages = [];
  for (const file of [...files].sort()) {
    if (!file.startsWith('src/') || !file.endsWith('.cppm') || file.endsWith('.view.cppm')) continue;
    const unit = await sourceTree(root, file);
    if (!unit.module || unit.module.endsWith('_p')) continue;
    for (const error of all(unit.tree, 'ERROR')) {
      const {start, end} = error.range();
      if (start.line !== end.line)
        throw Error(`${file}:${start.line + 1}: C++ parser lost declaration boundaries through line ${end.line + 1}`);
    }
    if (units.has(unit.module)) throw Error('Duplicate module: ' + unit.module);
    units.set(unit.module, {file, imports: unit.imports, items: exportsOf(unit, file, source)});
  }
  const route = (name) => 'reference/cpp/' + name + '/index.html';
  for (const [name, unit] of units) {
    if (name.includes(':')) continue;
    const included = new Set(),
      imports = new Set();
    function collect(id) {
      if (included.has(id)) return;
      const part = units.get(id);
      if (!part) throw Error('Missing exported partition ' + id);
      included.add(id);
      for (const imported of part.imports) {
        if (imported.startsWith(':')) collect(name + imported);
        else if (units.has(imported)) imports.add(imported);
      }
    }
    collect(name);
    const items = combine([...included].flatMap((id) => units.get(id).items));
    const metadata = topics[name] ?? {};
    const groups = [],
      topicGroups = [];
    const names = Map.groupBy(items, (item) => item.name.toLowerCase());
    const memberTopics = new Map(Object.entries(metadata.members ?? {}));
    const namespaces = Object.entries(metadata.namespaces ?? {});
    const namespace = (item) => namespaces.find(([prefix]) => item.qualified.startsWith(prefix + '::'));
    function symbol(item) {
      const siblings = names.get(item.name.toLowerCase());
      // A request() function and a Request type share a folded filename.
      // Keep the type URL stable, even if the function gets its own article later.
      const slug = siblings.length === 1 || (item.role !== 'function' &&
        siblings.filter((s) => s.role !== 'function').length === 1) ? item.name : item.anchor;
      const target = 'reference/cpp/' + name + '/' + slug + '.html';
      const scope = namespace(item);
      const title = scope ? scope[0].split('::').at(-1) + '::' + item.name : item.name;
      pages.push({
        ...item,
        title,
        route: target,
        kind: 'C++',
        module: name,
        groups: memberGroups(item, memberTopics.get(item.qualified)),
        members: undefined,
      });
      memberTopics.delete(item.qualified);
      return {
        name: title,
        anchor: item.anchor,
        role: item.role,
        href: url(target),
        summary: item.description?.split(/\n\s*\n/)[0],
      };
    }
    for (const [title, entries] of Object.entries(metadata.topics ?? {})) {
      const links = [];
      for (const [qualified, description] of Object.entries(entries)) {
        const index = items.findIndex((i) => i.qualified === qualified);
        if (index < 0 || !description)
          throw Error('Invalid featured declaration ' + qualified + ' in ' + name);
        const [item] = items.splice(index, 1);
        links.push(symbol({...item, description}));
      }
      groups.push({title, items: links});
      topicGroups.push({title, links: links.map((item) => item.href)});
    }
    // An undocumented free declaration is more useful inline. Give every
    // compound type a stable owner for its members, even outside curated topics.
    const entry = (item) => item.members.length || item.description ? symbol(item) : item;
    groups.push(...grouped(items.filter((item) => !namespace(item)).map(entry)));
    for (const scope of namespaces) {
      const entries = items.filter((item) => namespace(item) === scope);
      if (!entries.length) throw Error('Empty reference namespace: ' + scope[0]);
      for (const group of grouped(entries.map(entry))) {
        group.title = scope[1] + ' ' + group.title.toLowerCase();
        groups.push(group);
        const links = group.items.filter((item) => item.href).map((item) => item.href);
        if (links.length) topicGroups.push({title: group.title, links});
      }
    }
    if (memberTopics.size) throw Error('Unknown member owner: ' + [...memberTopics.keys()].join(', '));
    if (imports.size)
      groups.push({
        title: 'Re-exported modules',
        items: [...imports].sort().map((id) => ({name: id, href: url(route(id))})),
      });
    pages.push({
      kind: 'C++',
      role: 'module',
      title: name,
      module: name,
      route: route(name),
      moduleFiles: [...included].map((id) => units.get(id).file),
      signature: 'import ' + name + ';',
      description: metadata.description,
      source: source(unit.file),
      groups,
      topicGroups,
    });
  }
  for (const key of Object.keys(topics)) if (!units.has(key)) throw Error('Unknown module ' + key);
  if (!pages.length) throw Error('No exported C++ modules');
  return pages;
}
