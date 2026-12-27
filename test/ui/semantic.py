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
command = args[:args.index("-o")] + ["-fsyntax-only", "-Xclang", "-verify", "-xc++", "-"]
support = """#include <string>
import retinue.layout;
using namespace retinue::ui;
namespace retinue::ui { template<class F> auto onChanged(F invoke) { return invoke(); } }
"""
cases = []


def check(source, message=None):
    assert "\n" not in source
    expected = " // expected-error {{" + message + "}}" if message else ""
    cases.append(f"namespace case_{len(cases)} {{ {source} }}" + expected)


def verify():
    # The plugin stops at the first invalid top-level declaration. Group all
    # cases under one namespace, with a separate scope and source line per case.
    data = ("namespace checks {\n" + "\n".join(cases) + "\n}\n").encode()
    edits = subprocess.run([viewc, "--edits", "semantic.view.cpp"], input=data, capture_output=True, check=True)
    for line in reversed(edits.stdout.splitlines()):
        offset, length, replacement = line.split(b" ", 2)
        i = int(offset)
        data = data[:i] + replacement + data[i + int(length):]
    result = subprocess.run(command, cwd=unit["directory"], input=support + data.decode(), capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


check("struct Panel : View { int x; auto body() const { return Button(\"Press\", [n=x]{ return n; }); } };")
check("struct Panel : View { auto body() const { return 3; } };", "must produce view content")
check("struct Panel : View { auto body() { return Text(\"ok\"); } };", "must be const")
check("struct Panel : View { int x; auto body() const { return Button(\"Press\", [this]{return x;}); } };",
      "borrows a temporary view")
check("auto helper() { int x=1; return Button(\"Press\", [&]{return x;}); }", "borrows a local variable")
check("struct Panel : View { [[retinue::Observable]] int count{0}; };", "transient view")
check("struct Model { [[retinue::Observable]] int count{0}; };")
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
check('auto panel() { return ScrollView({.limit={100,90}}, {}) { Text("header"); '
      'auto value = std::string("body"); Text(value); Text("footer"); }; }')
check('auto panel() { return VStack() { Text("header"); int x=1; Button("Press", [&]{ ++x; }); }; }',
      "borrows a local variable")
verify()
