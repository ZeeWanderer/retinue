"""Revalidate existing Clang consumers after an interrupted Ninja build."""
import os
from pathlib import Path
import re
import subprocess
import sys


def recover():
    # CMake lists direct imports in dyndep and the complete closure in each
    # Clang module map. The map itself is a static input to the compile edge.
    targets = subprocess.check_output(["ninja", "-t", "targets", "all"], text=True)
    times = {}
    for line in targets.splitlines():
        name, _, rule = line.rpartition(": ")
        if not name.endswith(".o.modmap") or not rule.startswith("CXX_DYNDEP"):
            continue
        mapping = Path(name)
        obj = mapping.with_suffix("")
        if not obj.is_file() or not mapping.is_file():
            continue
        built = obj.stat().st_mtime_ns
        if mapping.stat().st_mtime_ns > built:
            continue
        for path in re.findall(r'^-fmodule-file="[^=]+=(.+\.pcm)"$', mapping.read_text(), re.M):
            if path not in times:
                try:
                    times[path] = os.stat(path).st_mtime_ns
                except FileNotFoundError:
                    times[path] = None
            if times[path] is None or times[path] > built:
                os.utime(mapping)
                break


if __name__ == "__main__":
    os.chdir(sys.argv[1])
    recover()
