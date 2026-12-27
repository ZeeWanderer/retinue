import fs from 'node:fs/promises';
import path from 'node:path';
import {unified} from 'unified';
import markdown from 'remark-parse';
import gfm from 'remark-gfm';
import rehype from 'remark-rehype';
import stringify from 'rehype-stringify';
import {visit} from 'unist-util-visit';
import {root, work, repository, sourceRevision, url} from './paths.mjs';
import {publicFiles} from './public-files.mjs';
import {cppPages} from './cpp-symbols.mjs';
import {relatedTopics} from './catalog.mjs';
import {guideLinks} from './guide-links.mjs';
import {linkInlineCode} from './markdown.mjs';

const parser = unified().use(markdown).use(gfm);
const html = unified().use(rehype).use(stringify);
export function prose(text, links = {}, resolveCode) {
  if (!text) return '';
  // Definitions must exist while parsing shortcut references, not only during rendering.
  const body = Object.keys(links).length
    ? parser.parse(
        text +
          '\n\n' +
          Object.entries(links)
            .filter(([key]) => !/[\n\]]/.test(key))
            .map(([key, href]) => '[' + key + ']: ' + href)
            .join('\n'),
      )
    : parser.parse(text);
  visit(body, 'link', (node) => {
    if (links[node.url]) node.url = links[node.url];
    else if (!/^(?:https?:\/\/|mailto:|#)/.test(node.url)) {
      // Unknown symbols are text, never guessed URLs.
      node.type = 'emphasis';
      delete node.url;
    }
  });
  linkInlineCode(body, resolveCode);
  return html.stringify(html.runSync(body));
}

export async function prepareReference() {
  const files = publicFiles(),
    ref = sourceRevision();
  const source = (filename, line) => {
    if (!filename) return;
    const rel = path.isAbsolute(filename) ? path.relative(root, filename) : filename;
    return files.has(rel) ? repository + '/blob/' + ref + '/' + rel + (line ? '#L' + line : '') : undefined;
  };
  const topics = JSON.parse(await fs.readFile(new URL('./topic-groups.json', import.meta.url), 'utf8'));
  const pages = await cppPages(root, files, source, topics);
  if (new Set(pages.map((p) => url(p.route))).size !== pages.length) throw Error('Duplicate API route');
  const neighbors = new Map();
  for (const page of pages) {
    for (const {title, links} of page.topicGroups ?? []) {
      const group = page.groups.find((group) => group.title === title);
      // Recommend small curated peer groups, never an entire namespace.
      for (const link of links.length <= 8 ? links : []) {
        const items = group.items.filter((item) => item.href !== link);
        if (items.length && items.every((item) => item.href)) neighbors.set(link, {title, items});
      }
    }
  }
  const dir = path.join(work, 'api');
  const resolveCode = guideLinks(pages, files, source, (dir) => repository + '/tree/' + ref + '/' + dir);
  await fs.rm(dir, {recursive: true, force: true});
  for (const p of pages) {
    delete p.moduleFiles;
    p.related = relatedTopics(p.route);
    const own = url(p.route);
    p.neighbors = neighbors.get(own);
    const resolve = (code) => {
      const href = resolveCode(code, p);
      return href === own ? undefined : href;
    };
    function render(item) {
      if (item.summary) item.summaryHtml = prose(item.summary, {}, resolve);
      if (item.signature) {
        item.tokens = item.signature
          .split(/([\w]+(?:::[\w]+)*)/)
          .map((text, i) => ({
            text,
            href: i % 2 && text !== item.name && !text.startsWith('std::') && !text.startsWith('detail::')
              ? resolve(text) : undefined,
          }));
      }
      for (const member of item.members ?? []) render(member);
      if (item.description && item === p && !/^[#`|*-]/.test(item.description)) {
        const [first, ...rest] = item.description.split(/\n\s*\n/);
        p.abstract = prose(first, item.links, resolve);
        item.description = rest.join('\n\n');
      }
      if (item.description) item.html = prose(item.description, item.links, resolve);
      delete item.description;
      delete item.links;
    }
    render(p);
    for (const group of p.groups) for (const item of group.items) render(item);
    const file = path.join(dir, p.route + '.json');
    await fs.mkdir(path.dirname(file), {recursive: true});
    await fs.writeFile(file, JSON.stringify(p));
  }
  const list = pages.map(({route, kind, role, title, redirect, topicGroups}) => ({
    route,
    kind,
    role,
    title,
    redirect,
    topicGroups,
  }));
  await fs.writeFile(path.join(work, 'api-pages.json'), JSON.stringify(list));
  return {api: list, resolveCode};
}
