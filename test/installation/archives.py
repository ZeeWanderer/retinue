"""Compare both portable packages to a clean install, independently of the local prefix."""
import argparse
import hashlib
from pathlib import Path
import shutil
import stat
import subprocess
import tarfile
import tempfile
import zipfile


def digest(stream):
    with stream:
        return hashlib.file_digest(stream, "sha256").digest()


def installed(prefix):
    entries = {}
    for path in prefix.rglob("*"):
        name = path.relative_to(prefix).as_posix()
        if path.is_symlink():
            entries[name] = ("link", str(path.readlink()))
        elif path.is_file():
            entries[name] = (path.stat().st_mode & 0o111, digest(path.open("rb")))
    return entries


def verify(expected, entries):
    actual = dict(entries)
    assert len(entries) == len(actual), "duplicate archive member"
    assert actual.keys() == expected.keys(), actual.keys() ^ expected.keys()
    for name in expected:
        assert actual[name] == expected[name], name


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("build", type=Path)
parser.add_argument("--qemu", help="also check installed entry points on an emulated baseline CPU")
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
build = args.build.resolve()
with tempfile.TemporaryDirectory(dir=build) as directory:
    repo = Path(directory)
    (repo / "_build/cxx").mkdir(parents=True)
    (repo / "_build/cxx/release").symlink_to(build)
    for source in ("scripts/stage-clients", "scripts/lib/staging.sh"):
        (repo / source).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / source, repo / source)
    sentinel = repo / "prod/bin/unrelated"
    sentinel.parent.mkdir(parents=True)
    sentinel.touch()
    before = sentinel.stat()
    clean = repo / "clean"
    subprocess.run(["cmake", "--install", build, "--prefix", clean], check=True, stdout=subprocess.DEVNULL)
    expected = installed(clean)
    assert expected["bin/wfinspect"] == ("link", "retinue-inspect")
    for name in ("manifest.json", "background.js", "watch.js"):
        assert expected["share/retinue/games/poe2/market-alerts/" + name][1] == digest(
            (root / "tools/poe2-live/extension" / name).open("rb"))
    assert {name for name in expected if name.startswith("share/bash-completion/")} == {
        f"share/bash-completion/completions/{command}.bash"
        for command in ("retinue", "retinue-inspect", "wfinspect")
    }
    for program in ("bin/retinue", "bin/retinue-daemon", "bin/wf-luau-decompiler",
                    "libexec/unoodle", "libexec/wfcompanion-debug-output.exe"):
        assert expected[program][0] == 0o111, program

    subprocess.run([repo / "scripts/stage-clients", "prod", "package", "retinue-test"],
                   check=True, stdout=subprocess.DEVNULL)
    assert sentinel.stat().st_ino == before.st_ino and not (repo / "prod/bin/retinue").exists()
    with tarfile.open(repo / "releases/retinue-test.tar.gz") as archive:
        entries = []
        for entry in archive:
            if entry.isdir():
                continue
            value = (("link", entry.linkname) if entry.issym() else
                     (entry.mode & 0o111, digest(archive.extractfile(entry))))
            entries.append((entry.name.removeprefix("./"), value))
        verify(expected, entries)
    with zipfile.ZipFile(repo / "releases/retinue-test.zip") as archive:
        entries = []
        for entry in archive.infolist():
            if entry.is_dir():
                continue
            mode = entry.external_attr >> 16
            value = (("link", archive.read(entry).decode()) if stat.S_ISLNK(mode) else
                     (mode & 0o111, digest(archive.open(entry))))
            entries.append((entry.filename, value))
        verify(expected, entries)
    print(f"Both archives match the clean installation ({len(expected)} entries)")
    if args.qemu:
        for program, flag in (
            ("bin/retinue", "--version"), ("bin/retinue-daemon", "--version"),
            ("bin/retinue-inspect", "--help"), ("bin/arccompanion", "--help"),
            ("bin/wfcompanion", "--help"), ("bin/poe2companion", "--help"),
            ("bin/wfgui", "--help"), ("libexec/unoodle", "--version"),
        ):
            subprocess.run([args.qemu, "-cpu", "Nehalem-v1", clean / program, flag],
                           check=True, timeout=30, stdout=subprocess.DEVNULL)
