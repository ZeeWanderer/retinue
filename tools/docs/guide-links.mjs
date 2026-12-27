import path from 'node:path';
import {url} from './paths.mjs';

export function guideLinks(pages, files, source, directory) {
  const targets = new Map(),
    vocabulary = new Map(),
    modules = new Map();
  function add(map, key, href) {
    if (!map.has(key)) map.set(key, href);
    else if (map.get(key) !== href) map.set(key, null);
  }
  function index(item, href) {
    if (!item.qualified) return;
    const parts = item.qualified.split('::');
    for (let start = 0; start < parts.length; start++) {
      const name = parts.slice(start).join('::');
      const bare = start === parts.length - 1;
      if (!bare || (item.role !== 'field' && /^[A-Z]/.test(name) && parts.at(-2) !== item.name))
        add(targets, name, href);
      if (item.role === 'function' && (!bare || parts.at(-2) !== item.name)) add(targets, name + '()', href);
    }
  }
  for (const page of pages) {
    const href = url(page.route);
    if (page.module && !vocabulary.has(page.module)) vocabulary.set(page.module, new Map());
    if (page.role === 'module') {
      add(targets, page.title, href);
      for (const file of page.moduleFiles) add(modules, file, href);
    } else {
      index(page, href);
      if (page.module) add(vocabulary.get(page.module), page.title, href);
    }
    function visit(item) {
      if (item.anchor) index(item, href + '#' + item.anchor);
      for (const child of item.members ?? []) visit(child);
    }
    for (const group of page.groups) group.items.forEach(visit);
  }
  const dirs = new Set();
  for (const file of files) {
    const href = modules.get(file) ?? source(file);
    const parts = file.split('/');
    if (parts.length > 1 || !targets.has(file)) add(targets, file, href);
    if (directory) for (let i = 1; i < parts.length; ++i) dirs.add(parts.slice(0, i).join('/'));
    if (/\.(proto|cppm?|hpp|mjs)$/.test(file))
      for (let i = 1; i < parts.length; ++i) add(targets, parts.slice(i).join('/'), href);
  }
  for (const dir of dirs) {
    const href = directory(dir);
    add(targets, dir + '/', href);
    if (dir.includes('/')) add(targets, dir, href);
  }
  const resolve = (code, owner) => {
    if (owner?.qualified) {
      const scope = owner.qualified.split('::');
      while (scope.length) {
        const name = [...scope, code].join('::');
        if (targets.has(name)) return targets.get(name) ?? undefined;
        scope.pop();
      }
    }
    const local = vocabulary.get(owner?.module);
    if (local?.has(code)) return local.get(code) ?? undefined;
    if (targets.has(code)) return targets.get(code) ?? undefined;
    const key = code
      .replace(/^(\w+(?:::\w+)+)<[\w ,:]+>$/, '$1')
      .replace(/^(\w+(?:::\w+)+)\([^()]*\)$/, '$1()');
    return targets.get(key) ?? undefined;
  };
  resolve.knows = (key) => targets.has(key);
  resolve.ambiguous = (key) => targets.get(key) === null;
  return resolve;
}

export function topicLinks(resolveCode, pages, schemas, commands) {
  const names = new Map(),
    cli = new Map(),
    missing = new Map(),
    imports = new Map();
  function add(name, href) {
    if (names.has(name) && names.get(name) !== href) names.set(name, null);
    else names.set(name, href);
  }
  for (const p of [...pages, ...schemas]) {
    const href = url(p.route ? p.route + '/' : '');
    add(p.source, href);
    add(path.basename(p.source), href);
    for (const [name, anchor, short = name.split('.').at(-1)] of p.symbols ?? []) {
      add(name, href + '#' + anchor);
      if (!resolveCode.knows(short)) add(short, href + '#' + anchor);
    }
  }
  const declarations = new Map(names);
  const declaration = (key) => declarations.get(key) ?? resolveCode(key);
  for (const p of pages) {
    const href = url(p.route ? p.route + '/' : '');
    const local = new Map();
    for (const [alias, symbol] of p.imports ?? []) {
      const target = declaration(symbol);
      if (!target || local.has(alias))
        throw Error(p.source + ': invalid reference import ' + alias + ': ' + symbol);
      local.set(alias, target);
    }
    imports.set(p.source, local);
    for (const [term, target] of p.terms ?? []) {
      const destination = target.startsWith('#')
        ? href + target
        : target.startsWith('https://')
          ? target
          : declaration(target);
      if (!destination) throw Error(p.source + ': invalid term target: ' + target);
      if (resolveCode.knows(term) || names.has(term))
        throw Error(p.source + ': ambiguous shared term ' + term);
      add(term, destination);
    }
  }
  const positional = new Set();
  for (const {path: parts, options} of commands) {
    if (options?.some((o) => o.positional)) positional.add(['retinue', ...parts].join(' '));
    const href = url(['reference/cli', ...parts].join('/') + '/');
    cli.set(['retinue', ...parts].join(' '), href);
  }
  function resolve(code, source) {
    const name = code.split(/\s+--?/)[0];
    const command =
      name.startsWith('retinue ') && !cli.has(name)
        ? [...positional].find((p) => name.startsWith(p + ' '))
        : name;
    const href = imports.get(source)?.get(code) ?? cli.get(command) ?? names.get(code) ?? resolveCode(code);
    if (!href) {
      if (!missing.has(source)) missing.set(source, new Set());
      missing.get(source).add(code);
    }
    return href;
  }
  return {resolve, missing};
}

export function unresolvedReferences(missing, ambiguous = () => false) {
  return [...missing].flatMap(([file, names]) =>
    [...names]
      .filter(
        (name) =>
          (/^[A-Z]\w*$/.test(name) && ambiguous(name)) ||
          /^(?:retinue\.|retinue::|(?:src|scripts|tools)\/[\w./-]+$)/.test(name),
      )
      .map((name) => file + ': ' + name),
  );
}
