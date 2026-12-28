"""The Mephisto MM V of tools/match/mm5.c. Most tests need its ROM, which is not in the repository: MM5_ROM names the
directory in which it lies."""
from __future__ import annotations

import hashlib
import os
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
ROM_SHA1 = "77cd6f8eeb03c713249db140d2541e3264328048"       # v5.1


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    out = tmp_path_factory.mktemp("mm5") / "mm5"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(ROOT / "tools/match/mm5.c"), "-o", str(out)], check=True)
    return out


@pytest.fixture(scope="module")
def rom():
    folder = os.environ.get("MM5_ROM")
    for path in Path(folder).iterdir() if folder else ():
        if path.is_file() and hashlib.sha1(path.read_bytes()).hexdigest() == ROM_SHA1:
            return path
    pytest.skip("no ROM of the Mephisto MM V: set MM5_ROM")


def tell(built, rom, *lines):
    return subprocess.run([str(built), str(rom)], input="\n".join(lines) + "\n", timeout=60, capture_output=True, text=True)


def test_no_rom(built, tmp_path):
    done = tell(built, tmp_path / "none")
    assert (done.returncode, done.stdout, done.stderr.count("\n")) == (1, "", 1)


def test_starts(built, rom):
    done = tell(built, rom, "new", "display")
    assert (done.returncode, done.stdout.splitlines()) == (0, ["ok", "display PLAY"]), done.stderr
