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
    assert set(phony) - set(listed) == {"FORCE", "has-python", "needs-curve", "size-limits", "c-test", "c-test-classic", "core-test-classic"}
    assert set(listed) <= set(phony) and len(listed) == len(set(listed))


@pytest.mark.parametrize("target, variable, asked", [
    ("test", "PY", "chess, numpy and pytest"), ("test-fast", "PY", "chess, numpy and pytest"),
    ("hosts", "CC64", "llvm-mos SDK"), ("game", "CC64", "llvm-mos SDK"), ("hosts", "PETCAT", "VICE"), ("hosts", "C1541", "VICE"), ("run", "X64SC", "VICE"), ("test-game", "X64SC", "VICE")])
def test_a_missing_tool_is_named(target, variable, asked, tmp_path):
    for folder in ("src", "examples", "model"):
        shutil.copytree(ROOT / folder, tmp_path / folder)
    for name in ("Makefile", "VERSION"):
        shutil.copy2(ROOT / name, tmp_path)
    present = [f"{name}=true" for name in ("CC64", "PETCAT", "C1541", "X64SC") if name != variable]
    code, said = run("make", "-s", f"{variable}=/nowhere/tool", *present, target, cwd=tmp_path)
    assert code != 0 and "/nowhere/tool" in said and asked in said


@pytest.mark.parametrize("program", ["chess-alone.prg", "example.prg"])
@pytest.mark.parametrize("place, fits", [
    (("TT=0xC000",), False), (("WORK=0xC000", "TT=0x8000"), False), (("TT=0xC000", "TT_KB=2"), False),
    (("TT=0xC000", "TT_KB=0"), True), (("WORK=0x9000", "TT=0x8000"), True)])
def test_a_program_in_c_whose_stack_the_engine_would_use_is_not_built(tmp_path, program, place, fits):
    code, said = run("make", "-s", f"{tmp_path}/{program}", f"IMAGE={tmp_path}", *place)
    if "is part of the llvm-mos SDK" in said:
        pytest.skip(said.strip())
    assert (code == 0) == fits and ("has its stack there" in said) != fits, said


@pytest.mark.parametrize("target", ["build/6502/basic.prg", "build/6502/core_sim"])
def test_a_target_alone_makes_its_directory(target, tmp_path):
    for folder in ("examples", "model", "tools"):
        shutil.copytree(ROOT / folder, tmp_path / folder)
    for name in ("Makefile", "VERSION"):
        shutil.copy2(ROOT / name, tmp_path)
    petcat = tmp_path / "petcat"                # makes its output, and so needs the directory
    petcat.write_text('#!/bin/sh\ncp "$6" "$4"\n')
    petcat.chmod(0o755)
    code, said = run("make", "-s", f"PETCAT={petcat}", target, cwd=tmp_path)
    assert code == 0 and (tmp_path / target).exists(), said


def test_the_suites_of_sim6502_run_at_three_places_and_a_failure_is_one(tmp_path):
    """With a program in its place that writes down what it is given. The real one is not needed for make test."""
    tree = tmp_path / "a tree"
    for folder in ("src", "model", "tools", "tests/sim6502"):
        shutil.copytree(ROOT / folder, tree / folder)
    for name in ("Makefile", "VERSION"):
        shutil.copy2(ROOT / name, tree)
    runner = tmp_path / "runner"
    runner.write_text(f'#!/bin/sh\necho "$@" >> "{tmp_path}/given"\ngrep -q "label caissa_go=" "${{2%/*}}/host.sym" && test ! -e "{tmp_path}/fail"\n')
    runner.chmod(0o755)
    code, said = run("make", f"SIM6502={runner}", "test-sim6502", cwd=tree)
    given = (tmp_path / "given").read_text().splitlines()
    assert code == 0, said
    assert given == [f"-s build/sim6502/{place}/caissa.6502" for place in ("usual", "low", "apart")]
    images = {(tree / f"build/sim6502/{place}/core.bin").read_bytes()[0x27:0x2D] for place in ("usual", "low", "apart")}
    assert images == {bytes([0, 0x80, 0, 0x90, 16, 0x02]), bytes([0, 0x70, 0, 0x80, 16, 0x02]), bytes([0, 0xC0, 0, 0x10, 16, 0x78])}
    write(tmp_path / "fail")
    assert run("make", f"SIM6502={runner}", "test-sim6502", cwd=tree)[0] != 0
    # Neither it nor docker: a make that finds nothing but what stands in /usr/bin and /bin.
    code, said = run("make", "SIM6502=", "PATH=/nowhere", "SHELL=/bin/sh", "-o", "sim6502-suites", "run-suite-usual", cwd=tree)
    assert code != 0 and "sim6502 is missing" in said and "docker" in said


def test_the_pipeline_runs_what_make_runs():
    """The step has no make, so it says the image and the places again."""
    makefile, pipeline = (ROOT / "Makefile").read_text(), (ROOT / ".woodpecker.yml").read_text()
    assert re.search(r"^SIM6502_IMAGE := (\S+)", makefile, re.M)[1] in pipeline
    assert f"for place in {re.search('^SUITE_PLACES := (.*)', makefile, re.M)[1]};" in pipeline


def test_a_match_without_its_sides_says_how():
    code, said = run("make", "-s", "match")
    assert code != 0 and "ARGS=" in said and "--openings" in said


@pytest.fixture
def tree(tmp_path):
    """A small repository with the layout, clean."""
    for name in ("Makefile", "VERSION", ".gitignore", "tools/lint.sh", "src/api.s", "tools/match/openings/openings_leo.txt"):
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
    for name in ("notes.txt", ".vscode/settings.json", "tests/__pycache__/a.pyc", "other/build/match/games.pgn"):
        write(tree / name)
    assert lint(tree) == (0, "")


def test_a_test_that_hangs_ends_the_run_and_is_named(tmp_path):
    """In a directory with a space in its name, which every path in a recipe has to stand."""
    tree = tmp_path / "with a space"
    (tree / "tests").mkdir(parents=True)
    for name in ("Makefile", "VERSION"):
        shutil.copy2(ROOT / name, tree)
    (tree / "tests/test_sleeps.py").write_text("import time\n\n\ndef test_that_sleeps():\n    time.sleep(60)\n")
    code, said = run("make", "-s", "-o", "all", "-o", "c-test", "-o", "c-test-classic", "TEST_LIMIT=2", "test-fast", cwd=tree)
    assert code != 0 and "Timeout (0:00:02)!" in said and "in test_that_sleeps" in said


def test_lint_finds_a_version_that_is_none(tree):
    (tree / "VERSION").write_text("v1.0\n")
    code, said = lint(tree)
    assert code != 0 and "VERSION is not MAJOR.MINOR.PATCH:\n  v1.0\n" in said
