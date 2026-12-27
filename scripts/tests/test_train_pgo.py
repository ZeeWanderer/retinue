import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch


tools = runpy.run_path(str(Path(__file__).resolve().parents[1] / "train-pgo.py"))
train = tools["train"]
collect = tools["collect"]


class ReleaseTraining(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()

    def test_isolated_cases_and_holdouts(self):
        holdouts = {"foundry-reflow", "drag-over-grid", "scene-change", "tooltip-toggle",
                    "scale-change", "replacement"}
        original = os.environ.get("LLVM_PROFILE_FILE")

        def replay(command, *, env, **kwargs):
            self.assertEqual(command[1:], ["--case", command[2], "--samples", "96"])
            self.assertNotIn(command[2], holdouts)
            path = Path(env["LLVM_PROFILE_FILE"])
            self.assertEqual(path.parent.parts[-2:], (app, command[2]))
            self.assertEqual(Path(env["HOME"]), path.parent)
            for key in ("CACHE", "CONFIG", "STATE", "DATA"):
                self.assertEqual(Path(env[f"XDG_{key}_HOME"]).parent, path.parent)
            path.with_name("1-123.profraw").touch()

        with patch("subprocess.run", side_effect=replay):
            for app, cases in tools["CASES"].items():
                files = collect(self.root, self.root, app, cases)
                self.assertEqual(len(set(files)), len(cases))
        self.assertEqual(os.environ.get("LLVM_PROFILE_FILE"), original)

    def test_missing_case_cannot_reuse_previous_run(self):
        (self.root / "old.profraw").touch()
        with patch("subprocess.run"), self.assertRaisesRegex(ValueError, "no profile data"):
            collect(self.root, self.root, "wfgui", ["hover"])

    def test_default_profile_matches_its_manifest(self):
        directory = tools["DEFAULT"]
        data = (directory / "render.profdata").read_bytes()
        manifest = json.loads((directory / "render.json").read_text())
        self.assertEqual(manifest["sha256"], hashlib.sha256(data).hexdigest())
        self.assertEqual(set(manifest["cases"]), set(tools["CASES"]))
        self.assertNotIn(b"/home/", data)
        self.assertNotIn(b"/var/", data)

    def test_local_paths_cannot_replace_default(self):
        with patch.dict(train.__globals__, DEFAULT=self.root), \
             patch("subprocess.check_output", return_value=b"/tmp/build/foo.cpp;_ZL3foov\n"):
            with self.assertRaisesRegex(ValueError, "non-portable"):
                tools["publish"]("llvm-profdata", self.root / "test.profdata",
                                 "/clang\nhash\n23.0\nx86_64\n")
        self.assertFalse((self.root / "render.json").exists())

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("clang++") and shutil.which("ninja"),
                         "needs the client toolchain")
    def test_automatic_selection_and_invalidation(self):
        project = self.root / "nested" / "checkout"
        directory = project / "cmake" / "profiles"
        directory.mkdir(parents=True)
        build = self.root / "out"
        shutil.copy(tools["ROOT"] / "cmake" / "ReleaseProfiles.cmake", project)
        (project / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.30)
project(Scope LANGUAGES CXX)
include(ReleaseProfiles.cmake)
foreach(target blend2d retinue_compute retinue_ui retinue_paint retinue_session consumer)
  add_library(${target} STATIC ${target}.cpp)
endforeach()
set_property(TARGET blend2d PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_compile_options(blend2d PRIVATE -mllvm --disable-loop-idiom-all)
target_sources(retinue_ui PUBLIC FILE_SET CXX_MODULES FILES views.cppm)
target_link_libraries(consumer PRIVATE retinue_ui)
retinue_render_profile()
""")
        for name in ("blend2d", "retinue_compute", "retinue_ui", "retinue_paint", "retinue_session", "consumer"):
            (project / f"{name}.cpp").touch()
        (project / "views.cppm").write_text("export module views;\n")
        (project / "consumer.cpp").write_text("import views;\n")

        def configure(mode="AUTO", flavor="Release"):
            subprocess.run(["cmake", "-S", project, "-B", build, "-G", "Ninja",
                            "-DCMAKE_CXX_COMPILER=clang++", "-DCMAKE_CXX_STANDARD=23",
                            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", f"-DRETINUE_PGO={mode}",
                            f"-DCMAKE_BUILD_TYPE={flavor}"], check=True, stdout=subprocess.DEVNULL)

        def selected():
            commands = json.loads((build / "compile_commands.json").read_text())
            for c in commands:
                if "-fprofile-use=" in c["command"]:
                    self.assertIn("-mllvm -static-func-strip-dirname-prefix=", c["command"])
            return sorted(Path(c["file"]).name for c in commands if "-fprofile-use=" in c["command"])

        configure()
        self.assertEqual(selected(), [])
        data = directory / "render.profdata"
        data.write_bytes(b"test input")
        major = subprocess.check_output(["clang++", "-dumpversion"], text=True).split(".")[0]
        manifest = directory / "render.json"
        fields = dict(clang=int(major), arch=os.uname().machine,
                      sha256=hashlib.sha256(data.read_bytes()).hexdigest())
        manifest.write_text(json.dumps(fields))

        def rebuild():
            subprocess.run(["cmake", "--build", build, "--target", "help"],
                           check=True, stdout=subprocess.DEVNULL)

        rebuild()
        self.assertEqual(selected(), ["blend2d.cpp", "retinue_compute.cpp", "retinue_paint.cpp",
                                      "retinue_session.cpp", "retinue_ui.cpp", "views.cppm"])
        configure("OFF")
        self.assertEqual(selected(), [])
        configure(flavor="Debug")
        self.assertEqual(selected(), [])
        configure()
        self.assertTrue(selected())
        for change in (dict(clang=0), dict(arch="wrong"), dict(sha256="wrong")):
            manifest.write_text(json.dumps(fields | change))
            rebuild()
            self.assertEqual(selected(), [])
        manifest.write_text(json.dumps(fields))
        rebuild()
        self.assertTrue(selected())
        data.unlink()
        rebuild()
        self.assertEqual(selected(), [])

    @unittest.skipUnless(shutil.which("llvm-profdata"), "needs llvm-profdata")
    def test_equal_app_weight_with_different_counter_totals(self):
        tool = self.root / "llvm-profdata"
        tool.symlink_to(shutil.which("llvm-profdata"))
        identity = f"{self.root}/clang\nfingerprint\n23.1.0\nx86_64\n"
        (self.root / "pgo-training.txt").write_text(identity)
        output = self.root / "trial.profdata"

        def synthetic(build, directory, app, cases):
            count = {"wfgui": 100, "wfcompanion": 10, "poe2companion": 50}[app]
            data = directory / f"{app}.txt"
            data.write_text(f":ir\n{app}_main\n1234\n1\n{count}\nmain\n1445\n1\n12345\n")
            return [data]

        with patch.dict(train.__globals__, RESEARCH=self.root, DEFAULT=self.root, collect=synthetic):
            train(self.root, output, update_default=True)
        self.assertEqual((self.root / "render.profdata").read_bytes(), output.read_bytes())
        manifest = json.loads((self.root / "render.json").read_text())
        self.assertEqual(manifest["clang"], 23)
        self.assertEqual(manifest["arch"], "x86_64")
        self.assertNotIn(str(self.root), json.dumps(manifest))
        self.assertEqual(Path(f"{output}.identity").read_text(), identity)
        self.assertEqual(tools["total_count"](tool, output), 30000)
        summary = subprocess.check_output([tool, "show", output], text=True)
        self.assertIn("Maximum function count: 10000", summary)
        names = subprocess.check_output([tool, "show", "--all-functions", output], text=True)
        self.assertNotIn("  main:", names)
        for app, count in (("wfgui", 100), ("wfcompanion", 10), ("poe2companion", 50)):
            self.assertIn(f"  {app}_main:", names)
            profile, = self.root.glob(f"trial-*/{app}.profdata")
            self.assertEqual(Path(f"{profile}.identity").read_text(), identity)
            self.assertEqual(tools["total_count"](tool, profile), count)
