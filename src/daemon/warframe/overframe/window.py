"""Optional GTK system browser for one Overframe request, launched by the desktop lease."""
import json
import os
from pathlib import Path
import re
import shutil
import socket
import sys
from urllib.parse import urlsplit

SITE = "https://overframe.gg"
EMPTY = '{"account":0,"name":""}'

# This runs in a separate script world. No remote page can message the daemon.
# Only the public identity or the requested build response crosses the pipe.
READ = """
if (location.origin !== site) return 'waiting';
async function get(path) {
    const reply = await fetch('/api/v1/' + path, {
        credentials:'same-origin', cache:'no-store', redirect:'error'
    });
    if (reply.status === 401 || reply.status === 403) return null;
    if (!reply.ok) throw Error('Overframe unavailable');
    const reader = reply.body.getReader();
    const decoder = new TextDecoder('utf-8', {fatal:true});
    let text = '', bytes = 0;
    for (;;) {
        const part = await reader.read();
        if (part.done) return text + decoder.decode();
        bytes += part.value.length;
        if (bytes > 4194304) throw Error('Response too large');
        text += decoder.decode(part.value, {stream:true});
    }
}
async function account() {
    const info = await get('auth-info/');
    if (info === null) return null;
    const user = JSON.parse(info).user;
    if (user === null) return null;
    if (!Number.isSafeInteger(user.id) || user.id <= 0 || typeof user.username !== 'string' ||
        !user.username || user.username.length > 256) throw Error('Invalid account');
    return {account:user.id, name:user.username};
}
const user = await account();
if (!user) return 'anonymous';
if (expected && String(user.account) !== expected) return 'expired';
if (!path) return JSON.stringify(user);
const body = await get(path);
if (!body || user.account !== (await account())?.account) return 'expired';
return body;
"""


def browser(root, action, expected, path, site=SITE):
    import gi
    gi.require_version("WebKit", "6.0")
    gi.require_version("Gtk", "4.0")
    from gi.repository import GLib, Gtk, WebKit

    if not Gtk.init_check():
        raise SystemExit(4)
    session = WebKit.NetworkSession.new(str(root / "data"), str(root / "cache"))
    session.get_cookie_manager().set_persistent_storage(
        str(root / "site.db"), WebKit.CookiePersistentStorage.SQLITE)
    view = WebKit.WebView(network_session=session)
    loop = GLib.MainLoop()
    result = None
    login = action == "login"
    pending = False
    again = False

    def finish(value):
        nonlocal result
        result = value
        loop.quit()

    def received(widget, job):
        nonlocal pending
        pending = False
        try:
            value = widget.call_async_javascript_function_finish(job).to_string()
        except GLib.Error:
            # Navigation during interactive sign-in invalidates the old page.
            if not login:
                finish(None)
        else:
            if not login or value not in ("waiting", "anonymous"):
                finish(value)
                return
        if again:
            check()

    def check(*_):
        nonlocal pending, again
        if pending:
            again = True
            return
        if view.is_loading() or not (view.get_uri() or "").startswith(site + "/"):
            return
        pending, again = True, False
        args = GLib.Variant("a{sv}", {key: GLib.Variant("s", value) for key, value in
                                    (("site", site), ("expected", expected), ("path", path))})
        view.call_async_javascript_function(READ, -1, args, "retinue", None, None, received)

    def loaded(widget, event):
        if event == WebKit.LoadEvent.FINISHED:
            check()

    view.connect("load-changed", loaded)
    view.connect("web-process-terminated", lambda *_: finish(None))
    if login:
        window = Gtk.Window(title="Sign in to Overframe", default_width=960, default_height=760)
        window.set_child(view)
        window.connect("close-request", lambda *_: finish("cancel"))
        def location(*_):
            location = urlsplit(view.get_uri() or "")
            window.set_title(f"Overframe sign-in  |  {location.scheme}://{location.hostname or ''}")
        view.connect("notify::uri", location)
        session.get_cookie_manager().connect("changed", check)
        window.present()
        view.load_uri(site + "/account/")
    else:
        # A local, empty document gives fetch the right origin without loading
        # the account page, third-party scripts or advertisements for each read.
        view.load_html("<!doctype html>", site + "/")
    GLib.timeout_add_seconds(175 if login else 24, lambda: finish(None))
    loop.run()
    if not result or result == "waiting":
        raise SystemExit(1)
    if result == "cancel":
        raise SystemExit(5)
    return result


def request(root, command, open_window=browser):
    parts = command.split(" ", 2)
    action = parts[0]
    if action not in ("login", "logout", "status", "read"):
        raise SystemExit(1)
    if root.is_symlink() or (root.exists() and (not root.is_dir() or
            root.stat().st_uid != os.geteuid() or root.stat().st_mode & 0o077)):
        raise SystemExit(1)
    identity = root / "account"
    owner = identity.read_text("ascii") if identity.exists() else ""
    if action in ("read", "logout") and (not owner or owner != parts[1]):
        raise SystemExit(2)
    if action == "logout":
        shutil.rmtree(root)
        return EMPTY
    if action == "status" and not owner:
        return EMPTY
    if action == "login":
        if owner:
            raise SystemExit(3)
        if root.exists():
            shutil.rmtree(root)
        root.mkdir(mode=0o700)
    path = parts[2] if action == "read" else ""
    if action == "read" and not re.fullmatch(r"builds/(?:[1-9][0-9]*/|\?[A-Za-z0-9_%.~&=-]+)", path):
        raise SystemExit(1)
    result = open_window(root, action, owner, path)
    if result in ("expired", "anonymous"):
        identity.unlink(missing_ok=True)
        if action == "status":
            return EMPTY
        raise SystemExit(2)
    if action == "login":
        identity.write_text(str(json.loads(result)["account"]), "ascii")
    return result


def serve(open_window=browser):
    os.umask(0o077)
    with socket.socket(fileno=3) as channel:
        line = channel.makefile("rb").readline(2048)
        if not line.endswith(b"\n"):
            raise SystemExit(1)
        data = request(Path(sys.argv[1]).absolute(), line[:-1].decode("ascii"), open_window)
        channel.sendall(data.encode("utf-8"))


if __name__ == "__main__":
    serve()
