"""Set the version shared by CMake and release packaging."""

import argparse
from pathlib import Path
import re


def bump(root, version):
    number = r"(?:0|[1-9][0-9]*)"
    if not re.fullmatch(rf"{number}\.{number}\.{number}", version):
        raise ValueError("expected a release version in MAJOR.MINOR.PATCH form")
    (root / "VERSION").write_text(version + "\n", encoding="ascii")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    args = parser.parse_args()
    try:
        bump(Path(__file__).resolve().parents[1], args.version)
    except (ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
