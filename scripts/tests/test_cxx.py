import json
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest


tools = runpy.run_path(str(Path(__file__).resolve().parents[1] / "cxx.py"))
selection = tools["selection"]
commands = tools["commands"]


class SourceChecks(unittest.TestCase):
    def test_checkout_has_executable_launchers(self):
        root = Path(__file__).resolve().parents[2]
        if not (root / ".git").exists():
            self.skipTest("not a Git checkout")
        # With core.filemode=false the working copy can hide a broken checkout.
        paths = {"scripts/build-clients", "scripts/stage-clients", "scripts/clangd-views",
                 "scripts/generate-previews", "scripts/test-quiet", "scripts/test-release-portability",
                 "tools/rendering-docs/generate"}
        lines = subprocess.check_output(["git", "ls-files", "--stage", "--", *sorted(paths)],
                                        cwd=root, text=True).splitlines()
        self.assertEqual({line.split("\t")[1] for line in lines if line.startswith("100755 ")}, paths)

    def test_authored_files_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("src/ui/views.cppm", "src/ui/CMakeLists.txt", "test/ui/cards.view.cpp",
                         "vendor/engine.cpp", "_build/views/test/ui/cards.view.cpp",
                         "tools/viewc/main.cpp", "tools/wf-luau-decompiler/main.cpp"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            (root / "src/other.cpp").symlink_to(root / "vendor/engine.cpp")
            self.assertEqual(selection(root, ["src", "src/ui/views.cppm", "test/ui"]),
                             [Path("src/ui/views.cppm"), Path("test/ui/cards.view.cpp")])
            files = selection(root, [])
            self.assertIn(Path("tools/viewc/main.cpp"), files)
            self.assertNotIn(Path("tools/wf-luau-decompiler/main.cpp"), files)
            for path in ("vendor", "src/other.cpp", "src/missing", "_build"):
                with self.subTest(path=path), self.assertRaises(ValueError):
                    selection(root, ["src", path])

    def test_view_maps_to_both_actual_units_and_standalone_test_to_one(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build = root / "build"
            build.mkdir()
            paths = ["views/src/cards.view.cppm", "views/src/cards.view.cpp",
                     "views/test/cards.view.cpp", "../vendor/example.cpp"]
            db = [dict(directory=str(build), file=file, command="clang++ " + file) for file in paths]
            (build / "compile_commands.json").write_text(json.dumps(db))
            sources = [Path("src/cards.view.cppm"), Path("test/cards.view.cpp")]
            self.assertEqual(list(commands(root, build, sources)), db[:3])
            with self.assertRaisesRegex(ValueError, "no command"):
                list(commands(root, build, [Path("test/missing.cpp")]))
            bridge, = commands(root, build, [Path("src/warframe/debug_output.c")])
            self.assertIn("@" + str(build / "src/warframe/debug-bridge.rsp"), bridge["arguments"])
