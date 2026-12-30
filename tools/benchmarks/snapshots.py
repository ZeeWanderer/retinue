"""Freeze a frame replay with its actual runtime assets, outside the installation."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import tomllib

from reports import ROOT, SCHEMA, digest, fixture_digest, read_json, write_json

SUITE = "desktop-frames"
EXECUTABLE = Path("test/bench-frames")


def catalog():
    with Path(__file__).with_name("suites.toml").open("rb") as stream:
        return tomllib.load(stream)


def output(command):
    return subprocess.check_output(command, cwd=ROOT, text=True, stderr=subprocess.PIPE).strip()


def checkpoint_identity():
    if output(["git", "status", "--porcelain", "--ignore-submodules=none"]):
        raise ValueError("benchmark publication requires a clean checkout")
    return {"revision": output(["git", "rev-parse", "HEAD"]), "dirty": False}


def release_identity():
    identity = checkpoint_identity()
    revision = identity["revision"]
    version = (ROOT / "VERSION").read_text().strip()
    if f"v{version}" not in output(["git", "tag", "--points-at", revision]).splitlines():
        raise ValueError(f"release history requires v{version} on the measured commit; use --local for pre-tag trials")
    return {**identity, "version": version}


def verify_snapshot(root, snapshot):
    if snapshot["schema"] != SCHEMA or snapshot["suite"] not in catalog()["suite"]:
        raise ValueError("expected a C++ frame replay snapshot")
    if digest(root / EXECUTABLE) != snapshot["provenance"]["binary_sha256"]:
        raise ValueError("snapshot binary changed")
    if fixture_digest(["share/retinue/**/*"], root) != snapshot["assets_sha256"]:
        raise ValueError("snapshot assets changed")


def freeze(build, root, provenance, suite):
    spec = catalog()["suite"][suite]
    binary = root / EXECUTABLE
    root.mkdir(parents=True, exist_ok=False)
    binary.parent.mkdir()
    shutil.copy2(build / "test" / spec["target"], binary)
    for name in spec["resources"]:
        folder = Path("share/retinue") / name
        shutil.copytree(build / folder, root / folder)
    notes = output(["readelf", "-p", ".comment", binary]).splitlines()
    linker = next((line.partition("Linker: ")[2] for line in notes if "Linker: " in line), None)
    if not linker or "LLD" not in linker:
        raise ValueError("expected an LLD-linked C++ replay")
    manifest = {"schema": SCHEMA, "suite": suite, "workload": spec["workload"],
                "cases": spec["cases"] + spec.get("optional_cases", []), "adapter": spec["adapter"],
                "fixture_sha256": fixture_digest(spec["fixtures"]),
                "assets_sha256": fixture_digest(["share/retinue/**/*"], root),
                "build": {"CXX_version": output(["clang++", "--version"]).splitlines()[0],
                          "linker": linker, "preset": "release"},
                "provenance": {**provenance, "binary_sha256": digest(binary)}}
    write_json(root / "snapshot.json", manifest, exclusive=True)


def prepare(roots, *, identity=None):
    # Local rebuilds, even on a clean tree, do not prove which revision
    # produced a previously cached object. Only a fresh tree is publishable.
    for root in roots.values():
        if root.exists():
            raise FileExistsError(root)
    specs = catalog()["suite"]
    targets = [specs[name]["target"] for name in roots]
    command = ["./scripts/build-clients", "release"]
    if identity is None:
        provenance = {"dirty": None, "checkout_at_run": output(["git", "rev-parse", "HEAD"])}
        subprocess.run([*command, *targets], cwd=ROOT, check=True)
        for suite, root in roots.items():
            freeze(ROOT / "_build/cxx/release", root, provenance, suite)
        return
    with tempfile.TemporaryDirectory(dir=next(iter(roots.values())).parent) as folder:
        build = Path(folder).resolve() / "build"
        subprocess.run([*command, "--isolated", build, *targets], cwd=ROOT, check=True)
        for suite in roots:
            freeze(build, build.parent / suite, identity, suite)
        current = release_identity if "version" in identity else checkpoint_identity
        if current() != identity:
            raise ValueError("release source changed during preparation")
        for suite, root in roots.items():
            (build.parent / suite).rename(root)


def load_snapshot(root):
    snapshot = read_json(root / "snapshot.json")
    verify_snapshot(root, snapshot)
    return snapshot
