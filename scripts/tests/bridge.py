"""Exercise the standalone Windows target without touching the installed toolchain."""
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


source = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
root.mkdir()
build = root / "build"


def wrapper(name, extra=""):
    path = root / name
    tool = shutil.which(name)
    if not tool:
        raise RuntimeError(f"missing {name}")
    path.write_text(f'#!/bin/sh\n{extra}exec {shlex.quote(tool)} "$@"\n')
    path.chmod(0o755)
    return path


# Select a private copy of the runtime via the same driver queries used by
# the production target. Keep the remaining startup objects beside it.
driver = "x86_64-w64-mingw32-gcc"
runtime = Path(subprocess.check_output([driver, "-print-libgcc-file-name"], text=True).strip())
libs = root / "sdk"
libs.mkdir()
for path in runtime.parent.iterdir():
    if path.suffix in (".a", ".o") and path.name != "libgcc.a":
        (libs / path.name).symlink_to(path)
archive = libs / "libgcc.a"
shutil.copyfile(runtime, archive)
mingw = wrapper(driver, f"""case "$1" in
    -print-libgcc-file-name|-print-file-name=libgcc.a) echo {shlex.quote(str(archive))}; exit 0 ;;
esac
""")
compiler = wrapper("clang")
linker = wrapper("ld.lld")
header = root / "fixture.h"
header.touch()
body = (source / "src/warframe/debug_output.c").read_text()
(root / "debug_output.c").write_text('#include "fixture.h"\n' + body)
(root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.30)
project(bridge-check NONE)
set(CMAKE_C_COMPILER "{compiler}")
include("{source}/cmake/debug-bridge.cmake")
""")
subprocess.run(["cmake", "-S", root, "-B", build, "-G", "Ninja",
                f"-DMINGW_DRIVER={mingw}", f"-DBRIDGE_LINKER={linker}"], check=True)


def make():
    subprocess.run(["cmake", "--build", build, "--target", "warframe-debug-bridge"], check=True)
    return (build / "libexec/wfcompanion-debug-output.exe").stat().st_mtime_ns


stamp = make()
for item in (compiler, linker, mingw, archive, header):
    assert make() == stamp, f"unchanged bridge rebuilt before {item.name}"
    item.touch()
    current = make()
    assert current > stamp, f"bridge missed {item.name} replacement"
    stamp = current
assert make() == stamp, "bridge did not converge"
