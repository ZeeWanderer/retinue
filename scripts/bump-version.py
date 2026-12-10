"""Set the shared Cargo version and its Erlang/packaging mirror."""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tomllib


def bump(root, version):
    number = r"(?:0|[1-9][0-9]*)"
    if not re.fullmatch(rf"{number}\.{number}\.{number}", version):
        raise ValueError("expected a release version in MAJOR.MINOR.PATCH form")
    manifest, mirror, lock = (root / p for p in ("Cargo.toml", "VERSION", "Cargo.lock"))
    original = manifest.read_text()
    workspace = tomllib.loads(original)["workspace"]
    old = workspace["package"]["version"]
    if mirror.read_text().strip() != old:
        raise ValueError("VERSION and workspace.package.version already disagree")
    section = re.compile(r"(?ms)(^\[workspace\.package\][ \t]*\n)(.*?)(?=^\[|\Z)")
    updated = section.sub(lambda m: m[1] + re.sub(
        rf'(?m)^(version\s*=\s*"){re.escape(old)}(")', rf'\g<1>{version}\2', m[2]), original)
    if tomllib.loads(updated)["workspace"]["package"]["version"] != version:
        raise ValueError("cannot update workspace.package.version")
    # Preserve local edits too if Cargo cannot update the lockfile offline.
    before = {path: path.read_bytes() for path in (manifest, mirror, lock)}
    try:
        if old != version:
            manifest.write_text(updated)
            mirror.write_text(version + "\n")
        subprocess.run([*shlex.split(os.environ.get("CARGO", "cargo")), "update",
                        "--workspace", "--offline"], cwd=root, check=True)
    except (OSError, subprocess.CalledProcessError, KeyboardInterrupt):
        for path, content in before.items():
            path.write_bytes(content)
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    args = parser.parse_args()
    try:
        bump(Path(__file__).resolve().parents[1], args.version)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
