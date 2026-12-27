"""Check the production protoc dependency files with a private Ninja graph."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


source = Path(__file__).resolve().parents[2] / "src/protocol"


def build():
    subprocess.run(["cmake", "--build", "out"], cwd=project, check=True)
    return {p.relative_to(project / "out").as_posix(): p.stat().st_mtime_ns
            for p in (project / "out").rglob("*.pb.cc")}


def check_update(schema, expected):
    before = build()
    with (project / schema).open("a") as stream:
        stream.write("\n// changed\n")
    after = build()
    changed = {name for name in after if before[name] != after[name]}
    assert changed == expected, (schema, changed, expected)
    assert build() == after, "unchanged protocol regenerated"


with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    project = Path(directory)
    for file in [source / "schemas.cmake", *source.rglob("*.proto")]:
        copy = project / file.relative_to(source)
        copy.parent.mkdir(exist_ok=True, parents=True)
        shutil.copy2(file, copy)
    (project / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.30)
project(protocol NONE)
add_executable(protobuf::protoc IMPORTED)
set_target_properties(protobuf::protoc PROPERTIES IMPORTED_LOCATION "${PROTOC}")
include(schemas.cmake)
add_custom_target(emit ALL DEPENDS ${generated})
""")
    subprocess.run(["cmake", "-G", "Ninja", "-B", "out", "-DPROTOC=" + sys.argv[1]], cwd=project, check=True)
    check_update("warframe/builds.proto", {"warframe/builds.pb.cc", "warframe/stats.pb.cc", "service.pb.cc"})
    check_update("poe2/trade.proto", {"poe2/trade.pb.cc", "service.pb.cc"})
    check_update("common.proto", {"common.pb.cc", "service.pb.cc", "poe2/session.pb.cc",
                                  "warframe/account.pb.cc", "warframe/inventory.pb.cc", "warframe/builds.pb.cc",
                                  "warframe/stats.pb.cc", "warframe/trading.pb.cc", "warframe/world.pb.cc"})
