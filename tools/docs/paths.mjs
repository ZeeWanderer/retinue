import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';

export const root =
  process.env.DOCS_REPO_ROOT ?? path.resolve(fileURLToPath(new URL('../..', import.meta.url)));
export const work = path.join(root, '_build/documentation');
export const content = path.join(root, 'tools/docs/src/content/docs');
export const output = path.join(root, '_build/docs');
export const repository = 'https://github.com/ZeeWanderer/retinue';
export const publishedSite = 'https://zeewanderer.github.io/retinue/';
export const sourceRevision = () =>
  process.env.DOCS_SOURCE_REF ??
  execFileSync('git', ['rev-parse', 'HEAD'], {cwd: root, encoding: 'utf8'}).trim();
export const base = '/' + (process.env.DOCS_BASE ?? '/retinue/').split('/').filter(Boolean).join('/') + '/';
export const basePath = base === '//' ? '/' : base;
export const publicRoute = (route) =>
  route.startsWith('reference/cpp/')
    ? route
        .replace(/\/index\.html$/, '')
        .replace(/\.html$/, '')
        .replace(/\/$/, '')
    : route.replace(/\/$/, '');
export const url = (route = '') => {
  const [pathname, suffix = ''] = route.replace(/^\//, '').split(/([?#].*)/s);
  return basePath + (pathname.startsWith('reference/cpp/') ? publicRoute(pathname) + '/' : pathname) + suffix;
};
