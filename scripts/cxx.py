"""Format authored sources and analyze their actual Clang compilation units."""
import argparse
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
BRIDGE = Path("src/warframe/debug_output.c")
STANDALONE = {
    Path("tools/staging/exchange.c"): ["-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"],
    Path("tools/ghidra/tests/fixture.c"): ["-O0", "-g", "-fno-pie"],
}


def owned_files(root):
    files = set(STANDALONE)
    for base in ("src", "test", "tools/viewc", "tools/artwork"):
        for path in (root / base).rglob("*"):
            if path.suffix in {".c", ".cpp", ".cppm", ".h", ".hpp"} and path.is_file() and not path.is_symlink():
                files.add(path.relative_to(root))
    return files


def selection(root, paths):
    sources = owned_files(root)
    if not paths:
        return sorted(sources)
    result = set()
    for path in paths:
        target = (root / path).resolve()
        selected = {file for file in sources if (root / file).is_relative_to(target)}
        if not selected:
            raise ValueError(f"no Retinue sources under {path}")
        result.update(selected)
    return sorted(result)


def commands(root, build, sources):
    database = json.loads((build / "compile_commands.json").read_text())
    entries = {Path(row["directory"]) / row["file"]: row for row in database}
    flags = {**STANDALONE, BRIDGE: ["@" + str(build / "src/warframe/debug-bridge.rsp")]}
    for source in sources:
        if source in flags:
            unit = str(root / source)
            yield dict(file=unit, directory=str(build), arguments=["clang", *flags[source], "-c", unit])
            continue
        # A split component also has a generated implementation. Never run
        # Clang on the input dialect, or rewrite the generated files.
        path = (build / "views" if source.name.endswith((".view.cppm", ".view.cpp")) else root) / source
        if path not in entries:
            raise ValueError(f"{source}: no command for {path}; check target ownership")
        yield entries[path]
        if path.name.endswith(".view.cppm") and path.with_suffix(".cpp") in entries:
            yield entries[path.with_suffix(".cpp")]


def tidy(sources, preset, checks):
    build = ROOT / "_build/cxx" / preset
    prepare = ["scripts/build-clients", preset]
    # Configure/update the command database before selecting object targets.
    subprocess.run([*prepare, "warframe-debug-bridge"], check=True)
    units = list(commands(ROOT, build, sources))
    objects = [Path(row["output"]).relative_to(build) for row in units if "output" in row]
    if objects:
        subprocess.run([*prepare, *objects], check=True)
    tidy_binary = shutil.which("clang-tidy")
    if not tidy_binary:
        raise ValueError("clang-tidy not found")
    llvm = Path(tidy_binary).resolve().parent
    for row in units:
        if "command" in row:
            args = shlex.split(row["command"])
            if Path(args[0]).resolve().parent != llvm:
                raise ValueError(f"{args[0]} and clang-tidy must come from the same LLVM installation")
            for arg in args:
                if arg.startswith("@") and not (Path(row["directory"]) / arg[1:]).is_file():
                    raise ValueError(f"{row['file']}: missing compiler response file {arg}")
        if not Path(row["file"]).is_file():
            raise ValueError(f"missing compiler input {row['file']}")
    print(f"Checking {len(sources)} sources ({len(units)} compilation units)", flush=True)
    with tempfile.TemporaryDirectory(dir=build) as directory:
        (Path(directory) / "compile_commands.json").write_text(json.dumps(units))
        options = ["-checks", checks] if checks else []
        subprocess.run(["run-clang-tidy", "-p", directory, "-quiet", "-config-file", ROOT / ".clang-tidy",
                        *options], check=True)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=("format", "format-check", "tidy"))
    cli.add_argument("--preset", choices=("debug", "release"), default="release")
    cli.add_argument("--checks", help="additional tidy checks, e.g. bugprone-unchecked-optional-access")
    cli.add_argument("files", nargs="*")
    options = cli.parse_intermixed_args()
    try:
        sources = selection(ROOT, options.files)
        if options.action == "tidy":
            tidy(sources, options.preset, options.checks)
        else:
            flags = ["-i"] if options.action == "format" else ["--dry-run", "--Werror", "--ferror-limit=1"]
            # End the trailing builder's parameter clause before the first
            # child. Ordinary C++ files can use "in" as a variable name.
            views = {path for path in sources if path.name.endswith((".view.cppm", ".view.cpp"))}
            for files, style in (
                (set(sources) - views, "file"),
                (views, '{BasedOnStyle: InheritParentConfig, Macros: ["in=;"]}'),
            ):
                if files:
                    subprocess.run(["clang-format", "--style=" + style, *flags, *sorted(files)], cwd=ROOT, check=True)
    except (ValueError, OSError) as error:
        cli.error(str(error))
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode) from None


if __name__ == "__main__":
    main()
