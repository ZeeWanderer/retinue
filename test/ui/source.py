from pathlib import Path
import subprocess
import sys
import tempfile


def edits(text, expected=None, *, component=False):
    mode = "--component-edits" if component else "--edits"
    result = subprocess.run([sys.argv[1], mode, "panel.view.cppm"],
                            input=text, text=True, capture_output=True)
    if expected:
        assert result.returncode != 0 and expected in result.stderr, result
        return
    assert result.returncode == 0, result
    source = text.encode()
    for row in reversed(result.stdout.splitlines()):
        start, length, replacement = row.split(" ", 2)
        i = int(start)
        source = source[:i] + replacement.encode() + source[i + int(length):]
    return source.decode()


sample = '''return HStack() {
    Text("А"); // if (x) { ; }
    VStack() { Text(R"(};{)"); }.onTapGesture([]{ use(2); });
}.padding(8);'''
output = edits(sample)
assert len(output) == len(sample) and output.count("\n") == sample.count("\n")
assert output.startswith("return HStack() (")
assert 'Text("А"),' in output and '.onTapGesture([]{ use(2); });' not in output
assert 'Text(R"(};{)")' in output and '.onTapGesture([]{ use(2); })' in output
assert edits('void normal() { if (x) { a(); } }') == 'void normal() { if (x) { a(); } }'
explicit = 'auto body() const { if (flag) return a(); return b(); }'
assert edits(explicit) == explicit
plain = 'auto body(int i) const { log(i); }'
assert edits(plain) == plain
single = edits('auto body() const noexcept { auto read=[](){return 2;}; Text(read()); }')
assert 'buildBlock' not in single and 'return 2;' in single and 'return (' in single
multiple = edits('auto body() const { Text(a); auto [b,c]=pair(); Text(b); if(c) { Text(c); } }')
assert 'buildBlock' in multiple and 'buildEither' in multiple
assert multiple.index("Text(a)") < multiple.index("pair()") < multiple.index("Text(b)")
closure = edits('return rows(data, [](int n) { return n; }) { n in Text(n); Text(n); };')
assert 'return n;' in closure and 'auto const& n' in ' '.join(closure.split()) and 'buildBlock' in closure
inferred = edits(r'auto body() const { ForEach(items, \.owner.id) { row, index in Text(row.name); Text(index); }; }')
assert 'autoconst&row,autoconst&index' in ''.join(inferred.split()) and '::owner;' in inferred
assert '::id;' in inferred and '::buildBlock(' in inferred
explicit = edits('auto body() const { helper() { [x = read()] (Size slot) in Label(x, slot); }; }')
assert 'x = read()' in explicit and '(Size slot)' in explicit and 'buildBlock' not in explicit
normal = 'auto f() { return [](int n) -> ViewBuilder { return make(n); }; }'
assert edits(normal) == normal
ordinary = edits('auto body() const { HStack() { auto in = read(); in.label(); }; }')
assert 'auto in = read();' in ordinary and 'in.label()' in ordinary and 'auto const&' not in ordinary
paths = edits(r'auto key = \.owner.name; rows(values, \.self, build);')
assert '::KeyPath<>' in paths and '::owner;' in paths and '::name;' in paths
assert edits(r'auto s = R"(\.notAPath)";') == r'auto s = R"(\.notAPath)";'
edits(r'auto path = \.nested.;', 'expected a member name in key path')
edits(r'auto path = \.call();', 'use a lambda for computed keys')
edits('auto body() const { Text(1) }', "expected ';' after view expression")
edits('return HStack() {\n  for (auto& value: data) { Text(value); }\n}', 'panel.view.cppm:2:3: error: use ForEach')
edits('return VStack() {\n Text(a)\n}', "panel.view.cppm:2:2: error: expected ';'")
edits('return Group() { if (ok) { auto value = read() } }', "expected ';' after local declaration")
edits('ZStack() { Text(a);', 'panel.view.cppm:1:10: error: unclosed delimiter')
helper = '[[retinue::ViewBuilder]] auto label(bool show) const { if (show) { Text("1"); } Text("2"); }'
compiled = edits(helper)
assert 'dialect::attribute("ViewBuilder")->role' in compiled and "return ::retinue::ui::ViewBuilder::buildBlock(" in compiled
assert "::retinue::ui::ViewBuilder::buildEither" in compiled
edits('[[retinue::ViewBuilder]] int n;', "requires an auto function definition")
edits('[[retinue::ViewBuilder]] auto foo();', "expected builder function body")
field = edits('[[retinue::Observable]] int count{3};')
assert 'Observable<countValue> countSource{3}' in field
assert 'get=countRead,put=countWrite' in field
edits('[[retinue::Binding]] int n = 5;', "expected one property")
edits('[[retinue::Unknown]] int n;', "unknown retinue authoring attribute")
state = edits('[[retinue::State]] bool enabled{true};')
assert 'mountedProperty<"enabled"' in state and 'enabledProjection' in state
binding = edits('Toggle("On", $draft.options.enabled);')
assert 'draftProjection.binding(' in binding and '::options;' in binding and '::enabled;' in binding
edits('auto body() const { switch(v) { case 0: Text("bad"); } }', 'braced view body')
edits('[[retinue::FocusState]] bool field{true};', "focus starts unassigned")


with tempfile.TemporaryDirectory(dir=".") as scratch:
    folder = Path(scratch)
    source = folder / "tile.view.cppm"
    partition = folder / "tile.cppm"
    implementation = folder / "tile.cpp"
    template = """module;
#include <string>
module app.panel:tile;
import :style;
namespace app::panel {
struct Tile : View {
    int count;
    auto body() const {
        VStack() { Text("one"); };
    }
};
}
"""

    def generate(text):
        source.write_text(text)
        subprocess.run([sys.argv[1], source, partition, implementation], check=True)
        return partition.stat().st_mtime_ns, implementation.stat().st_mtime_ns

    original = generate(template)
    assert generate(template) == original
    declaration = partition.read_text()
    assert "count;" in declaration and "VStack" not in declaration
    assert "module app.panel:tile;" in declaration
    comparison = "bool operator==(Tile const&) const = default;"
    assert declaration.count(comparison) == 1
    assert comparison not in edits(template)
    editor = edits(template, component=True)
    assert editor.count(comparison) == 1 and "VStack" in editor
    assert editor.count("\n") == template.count("\n")
    code = implementation.read_text()
    assert "operator==" not in code
    assert "module app.panel;" in code and "import :tile;" in code and "import :style;" in code
    assert "Tile::body() const" in code and "return (" in code and '#line 8 ' in code
    edited = template.replace('Text("one");', 'Text("two");\n            Text("three");')
    revised = generate(edited)
    assert revised[0] == original[0] and partition.read_text() == declaration
    assert 'Text("three")' in implementation.read_text()
    generate(edited.replace("int count;", "float count;"))
    assert "float count;" in partition.read_text()
    for custom in (comparison, "bool operator==(Tile const&) const = delete;",
                   "friend bool operator==(Tile, Tile) { return false; }",
                   "auto operator<=>(Tile const&) const = default;"):
        authored = template.replace("    }\n};", "    }\n    " + custom + "\n};")
        generate(authored)
        for lowered in (partition.read_text(), edits(authored, component=True)):
            assert custom in lowered and lowered.count("operator") == 1
    helper = "struct Style { bool operator==(Style const&) const = default; };"
    generate(template.replace("struct Tile", helper + "\nstruct Tile"))
    assert comparison in partition.read_text() and helper in partition.read_text()
    external = "bool operator==(Tile const&, Tile const&) { return false; }"
    generate(template.replace("};\n}", "};\n" + external + "\n}"))
    assert external in partition.read_text() and comparison not in partition.read_text()

# A declaration, direct-list initializer, lambda, and condition are not calls.
ordinary = """struct HStack { HStack() { if (true) {} } };
void Button(int) {}
auto wrapper = [](int x) { return x; };
void f() { for (;;) { break; } }
"""
assert edits(ordinary) == ordinary
custom = "auto item = app::banner<int>() { lower() { label; }; }.decorate() { card; };"
assert edits(custom) == "auto item = app::banner<int>() ( lower() ( label  )  ).decorate() ( card  );"
assert edits("return wrap(a, make() { child; });") == "return wrap(a, make() ( child  ));"

locals_ = edits("""return Group() { if (show) {
    bool enabled = test();
    unsigned int count = 2;
    app::Data<app::Key<int>> data{count};
    app::Data<app::Key<int>> const& value = data;
    app::Cell{value};
    app::strip<3>() { Text(enabled); };
} }""")
assert "bool enabled = test();" in locals_ and "int count = 2;" in locals_
assert "data{count};" in locals_ and "value = data;return " in locals_
assert "app::Cell{value}," in locals_ and "app::strip<3>() (" in locals_
assert "a * b," in edits("return Group() { if (ok) { a * b; c; } }")

interleaved = """return wrap(first, app::strip<3>() {
    Text(before());
    auto label = Group() { Text(read()); };
    label;
    if (show) { Text(one()); int n = two(); Text(n); }
}.padding(4));"""
compiled = edits(interleaved)
assert compiled.startswith("return wrap(first, ") and compiled.endswith(".padding(4));")
assert compiled.count("\n") == interleaved.count("\n")
assert compiled.count("app::strip<3>()") == compiled.count("read()") == 1
assert "auto label = Group() ( Text(read())  );" in compiled
assert compiled.index("before()") < compiled.index("read()") < compiled.index("one()") < compiled.index("two()")
edits("return Group() { Text(a); auto b = read() }", "expected ';' after local declaration")
