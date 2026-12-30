"""Release editor smoke check. Run after building clients with clangd on PATH."""
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
view = ROOT / "src/wfcompanion/views/relic_card_p.view.cppm"
source = view.read_text()
uri = view.as_uri()


def send(method, params, request=None):
    message = {"jsonrpc": "2.0", "method": method, "params": params}
    if request is not None:
        message["id"] = request
    data = json.dumps(message).encode()
    server.stdin.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    server.stdin.flush()


def get(request=None):
    while True:
        headers = {}
        while (line := server.stdout.readline()) != b"\r\n":
            assert line, "editor exited"
            name, value = line.split(b":",1)
            headers[name] = value
        message = json.loads(server.stdout.read(int(headers[b"Content-Length"])))
        if request is not None:
            if message.get("id") == request:
                return message["result"]
        elif message.get("method") == "textDocument/publishDiagnostics":
            diagnostic = message["params"]
            if not diagnostic["uri"].endswith(view.name):
                continue
            assert diagnostic["uri"] == uri, diagnostic
            return [d for d in diagnostic["diagnostics"] if d["severity"] == 1]


def change(version, edits):
    send("textDocument/didChange", {"textDocument":{"uri":uri,"version":version}, "contentChanges":edits})
    return get()


with subprocess.Popen([ROOT/"scripts/clangd-views","--background-index=false","--log=error"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE) as server:
    try:
        send("initialize", {"processId":None,"capabilities":{"textDocument":{"semanticTokens":{"requests":{"full":True},"formats":["relative"],"tokenTypes":[],"tokenModifiers":[]}}},"rootUri":ROOT.as_uri()},1)
        get(1)
        send("initialized", {})
        send("textDocument/didOpen", {"textDocument":{"uri":uri,"languageId":"cpp","version":1,"text":source}})
        assert not (errors:=get()), errors
        lines = source.splitlines()
        row = next(i for i,s in enumerate(lines) if "if (item.vaulted)" in s)
        col = lines[row].index("vaulted")
        point = {"line":row, "character":col}
        errors = change(2,[{"range":{"start":point,"end":dict(point,character=col+7)},"text":"badMember"}])
        assert errors and errors[0]["range"]["start"]==point, errors
        errors = change(3,[{"text":source.replace("item.name).font(19);","item.name).font(19)")}])
        assert errors and errors[0]["source"]=="retinue-viewc", errors
        assert not (errors:=change(4,[{"text":source}])), errors
        send("textDocument/hover", {"textDocument":{"uri":uri},"position":point},2)
        assert "vaulted" in str(get(2))
        send("textDocument/semanticTokens/full",{"textDocument":{"uri":uri}},4)
        data=get(4)["data"]
        line = column = 0
        found = False
        for i in range(0,len(data),5):
            dy, dx, length = data[i:i+3]
            line += dy
            column = dx if dy else column+dx
            if line==row and column==col and length==7:
                found = True
        assert found, "member token does not match the authored condition"
        augmented = source.replace("struct RelicCard", """inline auto strip() { return HStack(); }
struct Settings {
    [[retinue::Observable]] std::string title{"test"};
};
struct RelicCard""").replace("Suggestion item;", """Suggestion item;
    [[retinue::Binding]] bool active;
    struct Options { bool foo; bool operator==(Options const&) const = default; };
    [[retinue::State]] Options settings;
    [[retinue::ViewBuilder]]
    auto labels() const {
        if (active) { Text(item.name); strip() { Text("№"); auto name = item.name; Text(name); }; }
        ForEach(2u) { slot in Text(slot ? item.name : "other"); };
        Toggle("Test", $settings.foo);
    }""")
        assert "auto name = item.name;" in augmented
        assert not (errors:=change(5,[{"text":augmented}])), errors
        broken = augmented.replace("auto name = item.name;", "auto name = item.missing;")
        line = next(i for i,s in enumerate(broken.splitlines()) if "item.missing" in s)
        col = broken.splitlines()[line].index("missing")
        errors = change(6,[{"text":broken}])
        assert errors and errors[0]["range"]["start"]=={"line":line,"character":col}, errors
        broken = augmented.replace("slot ? item.name", "slot ? item.missing")
        line = next(i for i,s in enumerate(broken.splitlines()) if "item.missing" in s)
        col = broken.splitlines()[line].index("missing")
        errors = change(7,[{"text":broken}])
        assert errors and errors[0]["range"]["start"]=={"line":line,"character":col}, errors
        broken = augmented.replace("$settings.foo", "$settings.missing")
        line = next(i for i,s in enumerate(broken.splitlines()) if "$settings.missing" in s)
        col = broken.splitlines()[line].index("missing")
        errors = change(8,[{"text":broken}])
        assert any(e["range"]["start"]=={"line":line,"character":col} for e in errors), errors
        compared = source.replace(
            "\n\t};", "\n\t};\n\tinline bool same(RelicCard const& a, RelicCard const& b) { return a == b; }")
        assert "return a == b;" in compared and "operator==" not in compared
        assert not (errors:=change(9,[{"text":compared}])), errors
        custom = compared.replace("Suggestion item;", "Suggestion item; bool operator==(RelicCard const&) const { return false; }")
        assert not (errors:=change(10,[{"text":custom}])), errors
        send("shutdown",None,3)
        get(3)
        send("exit",None)
        server.stdin.close()
        assert server.wait(timeout=5)==0
    finally:
        if server.poll() is None:
            server.kill()
