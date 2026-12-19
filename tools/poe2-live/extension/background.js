const api = globalThis.browser ?? chrome;
const openFirst = 'Open this search with Live in Retinue and enable Market alerts';

function searchPath(value) {
  if (!value) return null;
  const url = new URL(value);
  if (url.origin !== 'https://pathofexile2.com' || url.username || url.password) return null;
  return url.pathname.match(/^\/(?:(?:fr|de|jp|br|ru|es|th|tr)\/)?trade\/search\/poe2\/([\w.%~-]+\/[\w-]+)\/live\/?$/)?.[1] ?? null;
}

async function badge(tabId, text, title) {
  await api.action.setBadgeText({tabId, text});
  await api.action.setTitle({tabId, title});
}

async function forward(path, count) {
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(path));
  const key = Array.from(new Uint8Array(digest), b => b.toString(16).padStart(2, '0')).join('');
  return new Promise(resolve => {
    const socket = new WebSocket('ws://127.0.0.1:37282/retinue/poe2/listings');
    const timer = setTimeout(() => finish(false), 2500);
    function finish(ok) {
      clearTimeout(timer);
      socket.onclose = socket.onerror = socket.onmessage = socket.onopen = null;
      socket.close();
      resolve(ok);
    }
    socket.onopen = () => socket.send(JSON.stringify({key, count}));
    socket.onmessage = e => finish(e.data === 'ok');
    socket.onclose = socket.onerror = () => finish(false);
  });
}

async function toggle(tab) {
  if (!searchPath(tab.url)) {
    await badge(tab.id, '!', 'Select an active PoE2 live item search');
    return;
  }
  try {
    await api.scripting.executeScript({target: {tabId: tab.id}, files: ['watch.js']});
  } catch {
    await badge(tab.id, '!', 'Reload the live search and try again');
  }
}

api.action.onClicked.addListener(toggle);

api.runtime.onMessage.addListener((message, sender, reply) => {
  if (sender.id !== api.runtime.id || sender.frameId !== 0 || !sender.tab) return;
  const id = sender.tab.id;
  if (message.stop) {
    badge(id, '', 'Toggle Retinue alerts for this live search').catch(() => {});
    return;
  }
  const path = searchPath(sender.url);
  const count = message.count;
  if (!path || path !== searchPath(sender.tab.url) || !Number.isInteger(count) || count < 0 || count > 100) {
    badge(id, '!', openFirst).catch(() => {});
    reply(false);
    return;
  }
  forward(path, count).catch(() => false).then(ok => {
    badge(id, ok ? 'ON' : '!', ok ? 'Stop Retinue alerts on this tab' : openFirst).catch(() => {});
    reply(ok);
  });
  return true;
});
