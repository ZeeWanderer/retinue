from pathlib import Path
import subprocess
import sys
import tempfile


def edits(text, expected=None):
    result = subprocess.run([sys.argv[1], "--edits", "panel.view.cppm"],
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
    [[retinue::ViewBuilder]]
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
    code = implementation.read_text()
    assert "module app.panel;" in code and "import :tile;" in code and "import :style;" in code
    assert "Tile::body() const" in code and "buildBlock(" in code and '#line 9 ' in code
    edited = template.replace('Text("one");', 'Text("two");\n            Text("three");')
    revised = generate(edited)
    assert revised[0] == original[0] and partition.read_text() == declaration
    assert 'Text("three")' in implementation.read_text()
    generate(edited.replace("int count;", "float count;"))
    assert "float count;" in partition.read_text()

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
