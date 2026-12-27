"""tools/set_version.py: the version is written wherever it is named, and the hash is that of the engine built with it."""
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture
def tree(tmp_path):
    for folder in ("src", "model", "tools", "docs"):
        shutil.copytree(ROOT / folder, tmp_path / folder, ignore=shutil.ignore_patterns("__pycache__"))
    for name in ("Makefile", "VERSION", "README.md", ".woodpecker.yml"):
        shutil.copy2(ROOT / name, tmp_path)
    return tmp_path


def run(tree, version):
    return subprocess.run([sys.executable, tree / "tools/set_version.py", version], capture_output=True, text=True)


def test_a_version_is_written_everywhere(tree):
    done = run(tree, "2.10.3")
    assert done.returncode == 0, done.stderr
    image = (tree / "build/6502/core.bin").read_bytes()
    assert image[-3:] == bytes([2, 10, 3]) and (tree / "VERSION").read_text() == "2.10.3\n"
    header = (tree / "src/include/caissa_core.h").read_text()
    assert re.findall(r"#define CAISSA_VERSION_M?[A-Z]+ (\d+)", header) == ["2", "10", "3"]
    sha, readme = hashlib.sha256(image).hexdigest(), (tree / "README.md").read_text()
    assert f"`{sha}`" in readme and "The engine of version 2.10.3 comes out" in readme and 'alt="version 2.10.3"' in readme
    assert f"IMAGE_SHA256: {sha}\n" in (tree / ".woodpecker.yml").read_text()
    assert (tree / "docs/badge-version.svg").read_text().count("2.10.3") == 3


@pytest.mark.parametrize("version", ["1.2", "v1.2.3", "1.2.256"])
def test_what_is_no_version_changes_nothing(tree, version):
    before = (tree / "VERSION").read_text()
    assert run(tree, version).returncode != 0 and (tree / "VERSION").read_text() == before
