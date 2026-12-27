import {all, children, sourceTree} from './cpp-source.mjs';

const commandTypes = new Set(['Branch', 'args::Command']);
const positionalTypes = new Set(['String', 'args::PositionalList']);
const valueTypes = new Set(['Option', 'args::ValueFlag', 'args::ValueFlagList']);
const optionTypes = new Set([...positionalTypes, ...valueTypes, 'args::Flag', 'args::HelpFlag']);
const text = (node) => node.text();
const strings = (node) => {
  if (node.kind() === 'string_literal') return JSON.parse(node.text());
  if (node.kind() === 'concatenated_string') return children(node).map(strings).join('');
  throw Error('Expected a literal in a command declaration: ' + node.text());
};

function members(tree, name) {
  const type = all(tree, 'struct_specifier').find((n) => n.field('name')?.text() === name);
  if (!type) throw Error('Missing argument group: ' + name);
  return children(type.field('body')).filter((c) => c.kind() === 'field_declaration');
}

function option(type, args, constants) {
  const [, name, help, aliases, ...rest] = args;
  const positional = positionalTypes.has(type);
  const names = positional
    ? [strings(name) + (type === 'args::PositionalList' ? '...' : '')]
    : children(aliases).map((value) =>
        value.kind() === 'char_literal' ? '-' + value.text().slice(1, -1) : '--' + strings(value),
      );
  const description = constants.get(help.text()) ?? strings(help);
  const value = valueTypes.has(type) ? strings(name) + (type === 'args::ValueFlagList' ? '...' : '') : undefined;
  return {
    names,
    value,
    description,
    positional,
    required: positional && aliases?.text() === 'Options::Required',
    defaultValue: rest.find((n) => n.kind() === 'number_literal')?.text(),
  };
}

// Read the declarative portion of main. Never invoke commands, activate a socket,
// or require a product installation to build a reference on a new checkout.
export async function commands(root) {
  const {tree} = await sourceTree(root, 'src/cli/main.cpp');
  const base = await sourceTree(root, 'src/arguments.cppm');
  const schema = await sourceTree(root, 'src/protocol/datasets.cppm');
  const constants = new Map();
  for (const decl of all(schema.tree, 'init_declarator')) {
    const [key, value] = children(decl);
    if (['string_literal', 'concatenated_string'].includes(value?.kind()))
      constants.set('std::string(query::' + key.text() + ')', strings(value));
  }

  const pages = [],
    globals = [],
    groups = new Map(),
    reused = new Map(),
    arrays = new Map();
  const target = (key) => {
    if (!groups.has(key)) throw Error('Unresolved command parent: ' + key);
    return groups.get(key);
  };
  function add(key, parent, name, summary) {
    const path = parent ? [...target(parent).path, name] : [];
    const page = {path, summary, options: []};
    pages.push(page);
    groups.set(key, page);
  }
  function attach(owner, arg) {
    const items = reused.get(arg) ?? groups.get(arg)?.options;
    if (!items) throw Error('Unresolved shared option: ' + arg);
    target(owner).options.push(...items);
  }
  function expand(type, fields, scope, owner) {
    for (const decl of fields) {
      const [kind, key, init] = children(decl);
      if (init?.kind() !== 'initializer_list') continue;
      const args = children(init),
        name = scope + key.text(),
        t = kind.text().split('<')[0];
      const parent = args[0].text();
      const dest = parent === 'group' || parent === 'command' ? owner : scope + parent;
      if (commandTypes.has(t)) add(name, dest, strings(args[1]), strings(args[2]));
      else if (optionTypes.has(t)) {
        const item = option(t, args, constants);
        if (type === 'Parser') globals.push(item);
        else target(dest).options.push(item);
        reused.set(name, [item]);
      } else throw Error('Unsupported argument field: ' + decl.text());
    }
  }
  expand('Parser', members(base.tree, 'Parser'), '', null);
  const optionGroups = new Map();
  for (const type of all(tree, 'struct_specifier')) {
    const name = type.field('name')?.text();
    if (!name?.endsWith('Options') || !type.field('body')) continue;
    const fields = children(type.field('body')).filter((c) => c.kind() === 'field_declaration');
    if (!fields.length) continue;
    const [owner, ref] = children(fields[0]);
    if (owner.text() === 'args::Command' && ref?.kind() === 'reference_declarator' &&
        children(ref)[0]?.text() === 'command') optionGroups.set(name, fields);
  }
  const main = all(tree, 'function_definition').find((n) =>
    n.field('declarator')?.text().startsWith('main('),
  );
  for (const statement of children(main.field('body'))) {
    if (statement.kind() === 'if_statement') break;
    if (statement.kind() === 'expression_statement') {
      const [call] = children(statement);
      const fn = call?.field('function');
      if (fn?.field('field')?.text() !== 'Add') throw Error('Unknown CLI attachment: ' + statement.text());
      attach(fn.field('argument').text(), children(call.field('arguments'))[0].text());
      continue;
    }
    if (statement.kind() === 'for_range_loop') {
      const list = statement.field('right');
      const names = list.kind() === 'identifier' ? arrays.get(list.text()) : children(list).map(text);
      const call = all(statement, 'call_expression')[0];
      if (!call?.field('function')?.text().endsWith('->Add'))
        throw Error('Unknown CLI loop: ' + statement.text());
      for (const name of names) attach(name.replace(/^&/, ''), children(call.field('arguments'))[0].text());
      continue;
    }
    if (statement.kind() !== 'declaration') throw Error('Unknown CLI setup: ' + statement.text());
    const [declType, ...vars] = children(statement);
    const t = declType.text().split('<')[0];
    if (t === 'args::Group') {
      groups.set(vars[0].text(), {options: []});
      continue;
    }
    for (const decl of vars) {
      const [id, init] = children(decl);
      const args = children(init),
        key = id.text(),
        parent = args[0]?.text();
      if (t === 'Parser') add(key, null, '', strings(args[1]));
      else if (t === 'CommandsFor' || t === 'SteamCommands') {
        const fields = members(tree, t);
        const definition = fields[0].parent();
        const owner = key + '.group';
        if (t === 'CommandsFor') add(owner, parent, args[1].field('name').text(), strings(args[2]));
        else {
          const ctor = all(definition, 'field_initializer').find((n) => children(n)[0].text() === 'group');
          const [, name, summary] = children(children(ctor)[1]);
          add(owner, parent, strings(name), strings(summary));
        }
        expand(t, fields, key + '.', owner);
        for (const call of all(definition, 'call_expression')) {
          const name = call.field('function').text();
          if (name.endsWith('.Add'))
            attach(key + '.' + name.slice(0, -4), key + '.' + children(call.field('arguments'))[0].text());
        }
      } else if (optionGroups.has(t)) expand(t, optionGroups.get(t), key + '.', parent);
      else if (t === 'auto' && init.kind() === 'field_expression')
        groups.set(children(id).at(-1).text(), target(init.text()));
      else if (t === 'args::Command' && id.kind() === 'pointer_declarator')
        arrays.set(all(id, 'identifier')[0].text(), args.map(text));
      else if (commandTypes.has(t)) add(key, parent, strings(args[1]), strings(args[2]));
      else if (optionTypes.has(t)) {
        const item = option(t, args, constants);
        reused.set(key, [item]);
        if (args.at(-1).text() === 'global') globals.push(item);
        else target(parent).options.push(item);
      } else if (t !== 'auto' && t !== 'args::CompletionFlag')
        throw Error('Unknown CLI declaration: ' + decl.text());
    }
  }
  for (const page of pages) {
    page.options.push(...globals);
    const positional = page.options.filter((o) => o.positional);
    const branch = pages.some(
      (c) => c.path.length === page.path.length + 1 && page.path.every((word, i) => c.path[i] === word),
    );
    page.help = [
      'retinue',
      ...page.path,
      ...(branch ? ['[COMMAND]'] : []),
      '[OPTIONS]',
      ...positional.map((o) => (o.required ? o.names[0] : '[' + o.names[0] + ']')),
    ].join(' ');
  }
  return pages;
}
