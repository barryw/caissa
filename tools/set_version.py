#!/usr/bin/env python3
"""Writes a version wherever the repository names it, and the hash of the engine, which has the version in it.

    python3 tools/set_version.py 1.2.3       # `make bump` does it, through cog.toml
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def replace(name, *changes):
    """Each (pattern, text) once in the file: whatever is not there once is an error."""
    text = (ROOT / name).read_text()
    for pattern, new in changes:
        text, count = re.subn(pattern, lambda _: new, text)
        if count != 1:
            sys.exit(f"{name}: {count} places for {pattern}, not one")
    (ROOT / name).write_text(text)


def main(version):
    if not re.fullmatch(r"\d+\.\d+\.\d+", version) or max(map(int, version.split("."))) > 255:
        sys.exit(f"{version} is no MAJOR.MINOR.PATCH, each a byte")
    old = r"\d+\.\d+\.\d+"
    (ROOT / "VERSION").write_text(version + "\n")
    replace("src/include/caissa_core.h", *((rf"#define CAISSA_VERSION_{name} \d+", f"#define CAISSA_VERSION_{name} {number}")
                                           for name, number in zip(("MAJOR", "MINOR", "PATCH"), version.split("."))))
    replace("docs/badge-version.svg", (rf'aria-label="version {old}"', f'aria-label="version {version}"'),
            (rf"<title>version {old}</title>", f"<title>version {version}</title>"),
            (rf'textLength="\d+">{old}<', f'textLength="{min(33 + 7 * (len(version) - 5), 43)}">{version}<'))
    subprocess.run(["make", "-s", "image"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    image = hashlib.sha256((ROOT / "build/6502/core.bin").read_bytes()).hexdigest()
    replace("README.md", (rf'alt="version {old}"', f'alt="version {version}"'),
            (rf"The engine of version {old} comes out", f"The engine of version {version} comes out"),
            (r"Its SHA-256 is `[0-9a-f]{64}`", f"Its SHA-256 is `{image}`"))
    replace(".woodpecker.yml", (r"IMAGE_SHA256: [0-9a-f]{64}", f"IMAGE_SHA256: {image}"))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
