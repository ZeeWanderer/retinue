import fs from 'node:fs/promises';
import path from 'node:path';
import {root, work, content, repository, basePath, url, sourceRevision} from './paths.mjs';
import {topic, linkResolver, guideDefinitions} from './markdown.mjs';
import {topicLinks, unresolvedReferences} from './guide-links.mjs';
import {protocolPages} from './protocol.mjs';
import {commands} from './commands.mjs';
import {relatedAPI, category} from './catalog.mjs';
import {publicFiles} from './public-files.mjs';

const researchTopics = new Set([
  'alecaframe-overlay-catalog',
  'overwolf-alecaframe-overlay-research',
  'wfcd-parser-audit',
  'ui-composition-prototype',
  'blend2d-issues',
]);

const toolTopics = new Map([
  ['tools/benchmarks/README.md', 'developer/benchmarks'],
  ['tools/ui-reference/README.md', 'developer/ui-previews'],
  ['tools/ghidra/README.md', 'research/native-analysis'],
  ['tools/rendering-docs/README.md', 'developer/rendering-reference'],
]);

export function route(source) {
  if (toolTopics.has(source)) return toolTopics.get(source);
  const name = source.replace(/\.md$/, '');
  if (source === 'README.md') return '';
  if (source === 'docs/index.md') return '';
  if (source === 'docs/search.md') return 'search';
  if (source === 'docs/DEVELOPER.md') return 'developer';
  if (source.startsWith('docs/ui/')) return name.slice(5);
  if (researchTopics.has(path.basename(name))) return 'research/' + path.basename(name);
  if (source.startsWith('docs/developer/') || source.startsWith('docs/research/'))
    return name.slice(5).replace(/\/index$/, '');
  return 'guides/' + name.slice(5);
}

export async function prepare(resolveCode, api) {
  await fs.rm(content, {recursive: true, force: true});
  await fs.mkdir(content, {recursive: true});
  const ref = sourceRevision();
  const published = publicFiles();
  const sources = [...published].filter((p) => p.startsWith('docs/') && p.endsWith('.md')).sort();
  sources.push(...toolTopics.keys());
  const routes = new Map(sources.map((source) => [source, route(source)]));
  if (new Set(routes.values()).size !== routes.size) throw new Error('Duplicate documentation routes');
  routes.set('README.md', '');
  const assets = new Set([...published].filter((p) => p.startsWith('docs/images/')));
  for (const file of [...published])
    for (let dir = path.dirname(file); dir !== '.'; dir = path.dirname(dir)) published.add(dir);
  const resolve = linkResolver(routes, {base: basePath, repository, ref, assets, published});
  const pages = [];
  async function write(page) {
    const target = path.join(content, (page.route || 'index') + '.md');
    await fs.mkdir(path.dirname(target), {recursive: true});
    const frontmatter = {
      title: page.title,
      editUrl: page.source ? `${repository}/edit/master/${page.source}` : false,
    };
    const header = Object.entries(frontmatter)
      .map(([key, value]) => `${key}: ${JSON.stringify(value)}`)
      .join('\n');
    await fs.writeFile(target, `---\n${header}\n---\n\n${page.body}`);
    pages.push({route: page.route, title: page.title, source: page.source});
  }
  const inputs = await Promise.all(
    sources.map(async (source) => {
      const markdown = await fs.readFile(path.join(root, source), 'utf8');
      return {source, markdown, route: routes.get(source), ...guideDefinitions(markdown)};
    }),
  );
  const cli = await commands(root);
  const schemas = await protocolPages(root, url);
  const links = topicLinks(resolveCode, inputs, schemas, cli);
  for (const {source, markdown} of inputs) {
    const page = {
      ...topic(markdown, source, resolve, (code) => links.resolve(code, source)),
      source,
      route: routes.get(source),
    };
    const related = relatedAPI(page.route);
    if (related.length)
      page.body +=
        '\n## Related API\n\n' + related.map((item) => `- [${item.label}](${item.link})`).join('\n') + '\n';
    await write(page);
  }
  await fs.writeFile(
    path.join(work, 'unlinked-code.json'),
    JSON.stringify(
      Object.fromEntries([...links.missing].map(([file, names]) => [file, [...names].sort()])),
      null,
      2,
    ),
  );
  const errors = unresolvedReferences(links.missing, resolveCode.ambiguous);
  if (errors.length) throw Error('Unresolved project references:\n' + errors.join('\n'));
  for (const command of cli) {
    const name = ['retinue', ...command.path].join(' ');
    const commandRoute = 'reference/cli' + (command.path.length ? '/' + command.path.join('/') : '');
    const children = cli.filter(
      (child) =>
        child.path.length === command.path.length + 1 &&
        command.path.every((value, i) => child.path[i] === value),
    );
    const links = children
      .map((child) => `- [${child.path.at(-1)}](${url('reference/cli/' + child.path.join('/') + '/')})`)
      .join('\n');
    const options = command.options.map((o) => {
      const label = o.names.join(', ') + (o.value ? ' <' + o.value + '>' : '');
      const detail = o.required ? ' (required)' : o.defaultValue ? ' (default: ' + o.defaultValue + ')' : '';
      return '- `' + label + '`' + detail + ': ' + o.description.replaceAll('<', '&lt;');
    });
    await write({
      route: commandRoute,
      title: name,
      body: `${command.summary}\n\n[Command guide](${url('guides/cli/')})${command.path.includes('query') ? ` | [Queries and watches](${url('guides/query/')})` : ''}\n\n~~~text\n${command.help}\n~~~\n\n${children.length ? '## Subcommands\n\n' + links + '\n\n' : ''}## Arguments and options\n\n${options.join('\n')}\n`,
    });
  }
  for (const page of schemas) {
    page.body = page.body.replace('SOURCE_URL', `${repository}/blob/${ref}/${page.source}`);
    await write(page);
  }
  const groups = Map.groupBy(
    api.filter((p) => p.role === 'module'),
    (p) => category(p.title),
  );
  const index = [...groups]
    .map(
      ([name, list]) =>
        '## ' +
        name +
        '\n\n' +
        list
          .sort((a, b) => a.title.localeCompare(b.title))
          .map((p) => '- [' + p.title + '](' + url(p.route) + ')')
          .join('\n'),
    )
    .join('\n\n');
  await write({
    route: 'reference',
    title: 'API catalog',
    body:
      'Find a command, wire message or exported C++ declaration. Module pages include public members and source locations.\n\n' +
      '## Commands and schemas\n\n- [Command reference](' +
      url('reference/cli/') +
      ')\n' +
      schemas.map((p) => '- [' + p.title + '](' + url(p.route + '/') + ')').join('\n') +
      '\n\n' +
      index +
      '\n',
  });
  pages.push({route: 'research/benchmarks', title: 'Performance history'});
  await fs.writeFile(path.join(work, 'pages.json'), JSON.stringify(pages, null, 2));
  return {pages, assets};
}
