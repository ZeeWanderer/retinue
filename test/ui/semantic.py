"""Check the semantic pass with positive and intentionally ill-formed authoring."""
import json
from pathlib import Path
import shlex
import subprocess
import sys

build, viewc = sys.argv[1:]
# Reuse the real test consumer's language flags, plugin and BMI map. A
# stand-in SDK would not check that roles survive Clang serialization.
commands = json.loads((Path(build) / "compile_commands.json").read_text())
unit = next(c for c in commands if c["file"].endswith("/ui/blocks.view.cpp"))
args = shlex.split(unit["command"])
# Verify every intentionally invalid example in this translation unit.
command = args[:args.index("-o")] + ["-fsyntax-only", "-ferror-limit=0", "-Werror=defaulted-function-deleted",
                                      "-Xclang", "-verify", "-xc++", "-"]
support = """#include <concepts>
#include <functional>
#include <string>
#include <utility>
import retinue.layout;
using namespace retinue::ui;
namespace retinue::ui { template<class F> auto onChanged(F invoke) { return invoke(); } }
"""
cases = []
components = []


def check(source, message=None):
    assert "\n" not in source
    expected = " // expected-error {{" + message + "}}" if message else ""
    cases.append(f"namespace case_{len(cases)} {{ {source} }}" + expected)


def lower(source, mode):
    data = source.encode()
    edits = subprocess.run([viewc, mode, "semantic.view.cpp"], input=data, capture_output=True, check=True)
    for line in reversed(edits.stdout.splitlines()):
        offset, length, replacement = line.split(b" ", 2)
        i = int(offset)
        data = data[:i] + replacement + data[i + int(length):]
    return data.decode()


def verify():
    # The plugin stops at the first invalid top-level declaration. Group all
    # cases under one namespace, with a separate scope and source line per case.
    data = lower("namespace checks {\n" + "\n".join(cases) + "\n}\n", "--edits")
    result = subprocess.run(command, cwd=unit["directory"], input=support + "".join(components) + data,
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


check("struct Panel : View { int x; auto body() const { return Button(\"Press\", [n=x]{ return n; }); } };")
check("struct Panel : View { auto body() const { return 3; } };", "must produce view content")
check("struct Panel : View { auto body() { return Text(\"ok\"); } };", "must be const")
check("struct Panel : View { int x; auto body() const { return Button(\"Press\", [this]{return x;}); } };",
      "borrows a temporary view")
check("auto helper() { int x=1; return Button(\"Press\", [&]{return x;}); }", "borrows a local variable")
check("struct Panel : View { [[retinue::Observable]] int count{0}; };", "transient view")
check("struct Model { [[retinue::Observable]] int count{0}; };")
check("struct Model { [[retinue::State]] int count{0}; };", "mounted properties require a View")
check("auto helper() { int x=1; return [&]{ return x; }(); }")

check('struct Panel : View { auto body() const { return Button([] {}) { Text("OK"); }; } };')
check('auto helper() { int x=1; return Text("hi").onTapGesture([&]{ ++x; }); }', "borrows a local variable")
check('auto helper() { int x=1; return Button([]{}) { Text("hi"); }.onHover([&](bool){ ++x; }); }',
      "borrows a local variable")
check('auto helper() { int x=1; return DragGesture{}.onChanged([&](auto){ ++x; }); }', "borrows a local variable")
check('auto helper() { int x=1; return Observable{0}.binding().onChange([&](int){ ++x; }); }',
      "borrows a local variable")
check('void f() { struct Inner : View { auto body() const { return 42; } }; }', "must produce view content")
check('struct Outer : View { [[retinue::ViewBuilder]] auto label() const { Text("ok"); } };')
check('auto f() { int x=1; return onChanged([&]{ return x; }); }')
marked = '[[clang::annotate("retinue", dialect::Role::retained)]]'
check(f'void custom({marked} auto later, auto immediate) {{immediate();}} '
      'void f() {int x=1; custom([&]{++x;}, []{});}', "borrows a local variable")
check(f'void custom({marked} auto later, auto immediate) {{immediate();}} '
      'void f() {int x=1; custom([]{}, [&]{++x;});}')
check(f'struct Save {{ Save({marked} auto fn) {{}} }}; void f() {{ int x=1; Save s([&]{{++x;}}); }}',
      "borrows a local variable")
check('struct Panel : View { auto body() const; }; auto Panel::body() const { return 1; }',
      "must produce view content")
check('struct Panel : View { [[retinue::Binding]] int count; auto body() const { return Text("ok"); } };')
check('struct Panel : View { auto body() const { auto x = 1; Button("Press", [&]{ ++x; }); } };',
      "borrows a local variable")
check('auto panel() { int n = 1; return FittingLayout(RemainingColumn{}) { Text("header"); }'
      '.content() { slot in Text(n ? "yes" : "no"); }; }', "borrows a local variable")
check('auto panel() { int n = 1; return FittingLayout(RemainingColumn{}) { Text("header"); }'
      '.content() { [n] slot in Text(n ? "yes" : "no"); }; }')
check('auto panel() { return ScrollView({.limit={100,90}}, {}) { Text("header"); '
      'auto value = std::string("body"); Text(value); Text("footer"); }; }')
check('auto panel() { return VStack() { Text("header"); int x=1; Button("Press", [&]{ ++x; }); }; }',
      "borrows a local variable")
check('auto f() { int x=1; auto a=[&]{++x;}; auto b=a; return Button("go", b); }', "borrows a local variable")
check('auto f() { int x=1; auto a=[&]{++x;}; return Button("go", std::move(a)); }', "borrows a local variable")
check('auto f() { int x=1; auto a=[&]{++x;}; return Button("go", std::forward<decltype(a)>(a)); }',
      "borrows a local variable")
check('auto f() { int x=1; auto a=[&]{++x;}; return Button("go", [a]{a();}); }', "borrows a local variable")
check('auto f() { int x=1; std::function<void()> a=[&]{++x;}; return Button("go", a); }',
      "borrows a local variable")
check('auto f() { int x=1; auto& y=x; return Button("go", [&y]{++y;}); }', "borrows a local variable")
check('auto f() { const int& x=1; return Button("go", [&x]{return x;}); }', "borrows a local temporary")
check('auto f() { int x=1; return Button("go", [&y=x]{++y;}); }', "borrows a local variable")
check('auto f() { int x=1; return Button("go", [p=&x]{++*p;}); }', "borrows a local variable")
check('struct Panel : View { int n; auto body() const { auto a=[this]{return n;}; return Button("go", a); } };',
      "borrows a temporary view")
check('struct Panel : View { int n; auto body() const; }; auto Panel::body() const { '
      'auto a=[this]{return n;}; return Button("go", std::move(a)); }', "borrows a temporary view")
check('struct Panel : View { int n; auto body() const { return Button("go", [&v=n]{return v;}); } };',
      "borrows a temporary view")
check('struct Panel : View { int n; auto body() const { return Button("go", [self=this]{return self->n;}); } };',
      "borrows a temporary view")
check('struct Panel : View { int n; auto body() const { return Button("go", [*this]{return n;}); } };')
check('auto f() { int x=1; auto a=[x]{return x;}; return Button("go", std::move(a)); }')
check('int& host(); auto f() { auto& h=host(); return Button("go", [&h]{++h;}); }')
check('auto move(auto now) { now(); return []{}; } auto f() { int x=1; return Button("go", move([&]{++x;})); }')


def component(fields, assertion):
    # Compile the same declaration edit as the partition, but keep the
    # body inline as clangd does. The consumer already imports the SDK.
    source = f"""module example:tile;
namespace component_{len(components)} {{
struct Opaque {{}};
struct Tile : View {{
    {fields}
    auto body() const {{ Text("ok"); }}
}};
static_assert({assertion});
}}
"""
    components.append(lower(source, "--component-edits").split("\n", 1)[1])


component("int n; int pair[2];", "Tile{{},1,{2,3}} == Tile{{},1,{2,3}} && Tile{{},1,{2,3}} != Tile{{},1,{2,4}}")
component("Opaque data;", "!std::equality_comparable<Tile>")
component("int& ref;", "!std::equality_comparable<Tile>")
component("int n; constexpr bool operator==(Tile const&) const { return false; }", "Tile{} != Tile{}")
component("int n; bool operator==(Tile const&) const = delete;", "!std::equality_comparable<Tile>")
verify()
