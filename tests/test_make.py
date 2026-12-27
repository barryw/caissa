"""The targets of the Makefile that say something: help, a missing tool, lint."""
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
# A make of its own, not one below the make that runs the tests, which would speak of -j.
OUTSIDE = {name: value for name, value in os.environ.items() if name not in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL")}


def run(*command, cwd=ROOT):
    done = subprocess.run(command, cwd=cwd, env=OUTSIDE, capture_output=True, text=True)
    return done.returncode, done.stdout + done.stderr


def test_make_alone_lists_the_targets():
    code, said = run("make", "-s")
    assert code == 0 and said == run("make", "-s", "help")[1]
    listed = re.findall(r"^  (\S+) +\S", said, re.M)
    phony = " ".join(re.findall(r"^\.PHONY: (.*)", (ROOT / "Makefile").read_text(), re.M)).split()
    assert set(phony) - set(listed) == {"FORCE", "has-python", "size-limits", "c-test"}
    assert set(listed) <= set(phony) and len(listed) == len(set(listed))


@pytest.mark.parametrize("target, variable, asked", [
    ("test", "PY", "chess, numpy and pytest"), ("test-fast", "PY", "chess, numpy and pytest"),
    ("hosts", "CC64", "llvm-mos SDK"), ("hosts", "PETCAT", "VICE"), ("hosts", "C1541", "VICE"), ("run", "X64SC", "VICE")])
def test_a_missing_tool_is_named(target, variable, asked, tmp_path):
    for folder in ("src", "examples", "model"):
        shutil.copytree(ROOT / folder, tmp_path / folder)
    shutil.copy2(ROOT / "Makefile", tmp_path)
    present = [f"{name}=true" for name in ("CC64", "PETCAT", "C1541", "X64SC") if name != variable]
    code, said = run("make", "-s", f"{variable}=/nowhere/tool", *present, target, cwd=tmp_path)
    assert code != 0 and "/nowhere/tool" in said and asked in said


@pytest.mark.parametrize("target", ["build/6502/basic.prg", "build/6502/core_sim"])
def test_a_target_alone_makes_its_directory(target, tmp_path):
    for folder in ("examples", "model", "tools"):
        shutil.copytree(ROOT / folder, tmp_path / folder)
    shutil.copy2(ROOT / "Makefile", tmp_path)
    petcat = tmp_path / "petcat"                # makes its output, and so needs the directory
    petcat.write_text('#!/bin/sh\ncp "$6" "$4"\n')
    petcat.chmod(0o755)
    code, said = run("make", "-s", f"PETCAT={petcat}", target, cwd=tmp_path)
    assert code == 0 and (tmp_path / target).exists(), said


def test_a_match_without_its_sides_says_how():
    code, said = run("make", "-s", "match")
    assert code != 0 and "ARGS=" in said and "--openings" in said


@pytest.fixture
def tree(tmp_path):
    """A small repository with the layout, clean."""
    for name in ("Makefile", ".gitignore", "tools/lint.sh", "src/api.s", "tools/match/openings/openings_long.txt"):
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, tmp_path / name)
    assert run("git", "init", "-q", cwd=tmp_path)[0] == 0
    run("git", "add", ".", cwd=tmp_path)
    return tmp_path


def lint(tree):
    return run("make", "-s", "lint", cwd=tree)


def write(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("")


def test_lint_lets_the_layout_and_the_outputs_be(tree):
    for name in ("build/6502/core.bin", "build/match/games.pgn", ".venv/bin/python", "docs/.DS_Store"):
        write(tree / name)
    assert lint(tree) == (0, "")


@pytest.mark.parametrize("name", ["notes.txt", "core/api.s", "src/sim/a.c", "src/notes.txt", "tools/a.py", "tools/new/a.py",
                                  "tools/match/openings/a.pgn", "tests/data/a.txt", "tests/a.o", "examples/a.prg",
                                  "a b.txt"])
def test_lint_finds_a_tracked_file_outside_the_layout(tree, name):
    write(tree / name)
    run("git", "add", name, cwd=tree)
    code, said = lint(tree)
    assert code != 0 and "outside the layout" in said and f"  {name}\n" in said


def test_lint_finds_a_tracked_file_that_is_ignored(tree):
    write(tree / "docs/.DS_Store")
    run("git", "add", "-f", "docs/.DS_Store", cwd=tree)
    code, said = lint(tree)
    assert code != 0 and ".gitignore covers" in said and "  docs/.DS_Store\n" in said


def test_lint_finds_a_tracked_file_that_make_builds(tree):
    write(tree / "src/tables.s")
    run("git", "add", ".", cwd=tree)
    with open(tree / "Makefile", "a") as f:
        f.write("\nsrc/tables.s: src/api.s\n\tcp $< $@\n")
    code, said = lint(tree)
    assert code != 0 and "make builds" in said and "  src/tables.s\n" in said and "  src/api.s" not in said


def test_lint_judges_tracked_files_only(tree):
    for name in ("notes.txt", ".vscode/settings.json", "tests/__pycache__/a.pyc", "core/build/match/games.pgn"):
        write(tree / name)
    assert lint(tree) == (0, "")


def test_a_test_that_hangs_ends_the_run_and_is_named(tmp_path):
    """In a directory with a space in its name, which every path in a recipe has to stand."""
    tree = tmp_path / "with a space"
    (tree / "tests").mkdir(parents=True)
    shutil.copy2(ROOT / "Makefile", tree)
    (tree / "tests/test_sleeps.py").write_text("import time\n\n\ndef test_that_sleeps():\n    time.sleep(60)\n")
    code, said = run("make", "-s", "-o", "all", "-o", "c-test", "TEST_LIMIT=2", "test-fast", cwd=tree)
    assert code != 0 and "Timeout (0:00:02)!" in said and "in test_that_sleeps" in said
