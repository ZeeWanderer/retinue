// One isolated-world observer per explicitly enabled tab. The site owns live search.
(async () => {
  const api = globalThis.browser ?? chrome;
  if (globalThis.retinueStop) {
    globalThis.retinueStop();
    return;
  }
  const route = location.href;
  const seen = new Set();
  const observer = new MutationObserver(update);
  let timer;
  function stop(clear = true) {
    observer.disconnect();
    clearTimeout(timer);
    window.removeEventListener('pagehide', onLeave);
    window.removeEventListener('popstate', update);
    delete globalThis.retinueStop;
    if (clear) api.runtime.sendMessage({stop: true}).catch(() => {});
  }
  function onLeave() { stop(); }
  async function send(count) {
    if (globalThis.retinueStop !== stop) return;
    if (location.href !== route) return stop();
    const ok = await api.runtime.sendMessage({count}).catch(() => false);
    if (!ok && globalThis.retinueStop === stop) stop(false);
  }
  function collect() {
    let added = 0;
    for (const row of document.querySelectorAll('.resultset .row[data-id]:not(.exchange)')) {
      const id = row.dataset.id;
      if (!id || seen.has(id)) continue;
      seen.add(id);
      if (!row.classList.contains('gone')) added++;
    }
    while (seen.size > 2048) seen.delete(seen.values().next().value);
    return added;
  }
  function update() {
    if (location.href !== route) return stop();
    if (timer) return;
    timer = setTimeout(() => {
      timer = undefined;
      const pending = collect();
      if (pending) send(Math.min(100, pending));
    }, 200);
  }
  globalThis.retinueStop = stop;
  collect();
  observer.observe(document, {childList: true, subtree: true, attributes: true, attributeFilter: ['data-id']});
  window.addEventListener('pagehide', onLeave);
  window.addEventListener('popstate', update);
  await send(0);
})();
