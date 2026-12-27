"""tools/coverage_report.py and the counting in the simulator, with a small game as all the tests that there are."""
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import coverage_report as report  # noqa: E402

FLOOR = {"floor": {"instructions": 0, "branch ways": 0}, "never": {}, "one way": {}}


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    """A core_sim that counts, and its image; make says where the assembler is."""
    tree = tmp_path_factory.mktemp("counting") / "tree"
    for folder in ("src", "model", "tools"):
        shutil.copytree(ROOT / folder, tree / folder, ignore=shutil.ignore_patterns("__pycache__"))
    for name in ("Makefile", "VERSION"):
        shutil.copy2(ROOT / name, tree)
    (tree / "where.mk").write_text("where:\n\t@echo '$(MOS)'\n")
    report.mark(tree / "src")
    environment = {**os.environ, "CFLAGS": "-O1 -DCOVERAGE"}
    subprocess.run(["make", "-j4", "-C", tree, "image", "relocatable", "build/6502/core_sim"], check=True, capture_output=True, env=environment)
    mos = subprocess.run(["make", "-s", "-C", tree, "-f", "Makefile", "-f", "where.mk", "where"], check=True, capture_output=True, text=True)
    mos = Path(mos.stdout.strip())
    if not (mos / "llvm-dwarfdump").exists():
        pytest.skip(f"no llvm-dwarfdump in {mos}: MOS= is the bin directory of an llvm-mos that has it")
    sources = {file.name: file.read_text().splitlines() for file in [*(tree / "src").glob("*.s"), tree / "build/6502/tables.s"]}
    return tree, sources, report.Image(tree / "build/6502", sources, mos)


def seen(built, directory, orders):
    directory.mkdir()
    tree, _, image = built
    subprocess.run([tree / "build/6502/core_sim", tree / "build/6502/core"], input=orders, text=True, check=True, capture_output=True,
                   env={**os.environ, "COVERAGE_6502": str(directory)})
    runs, strange = report.happened([image], [directory])
    assert strange == 0
    return runs


def ran_at(image, runs, name):
    """What happened at the first instruction of a name."""
    return runs.get(image.code[next(at for at, label in image.labels if label == name)], 0)


def test_what_is_code_is_what_the_assembler_read(built):
    """An instruction ends where the next begins, or data, or the image does: no two overlap, and none is a table's."""
    _, sources, image = built
    places = sorted(image.code)
    text = {at: sources[file][line - 1] for at, (file, line, _) in image.code.items()}
    assert len(places) > 6000
    assert all(1 <= after - at for at, after in zip(places, places[1:]))
    assert not [line for line in text.values() if re.match(r"\s*\.(byte|word|fill|zero)\b", line) and not report.BIT.match(line)]
    assert image.data[places[0]] == 0x4C and image.code[places[0]][0] == "api.s"        # the jump table


def test_an_instruction_that_no_test_reaches_shows_as_not_run(built, tmp_path):
    _, sources, image = built
    new = seen(built, tmp_path / "new", "new\n")
    game = seen(built, tmp_path / "game", "new\nposition startpos moves e2e4\ngo nodes 5\n")
    assert ran_at(image, new, "init") and ran_at(image, game, "init")
    assert not ran_at(image, new, "search") and ran_at(image, game, "search")
    few, never, *_ = report.engine([image], new, sources)
    more, fewer, one_way, wrong, in_macros = report.engine([image], game, sources)
    assert report.total(few)[0] == report.total(more)[0] == len(image.code)
    assert report.total(few)[1] < report.total(more)[1] == len(image.code) - len(fewer)
    assert "search" in {label for _, label in never} - {label for _, label in fewer}
    assert one_way and all(image.data[next(at for at, code in image.code.items() if code == where)] in report.BRANCHES
                           for where, _, _ in one_way)
    assert not wrong and in_macros > 30
    branch = next(at for at, (file, line, _) in image.code.items() if report.ALWAYS.search(sources[file][line - 1])
                  and image.data[at] in report.BRANCHES and image.code[at] in game)
    assert "says the source" in report.engine([image], {**game, image.code[branch]: report.RAN | report.NOT_TAKEN}, sources)[3][0]
    # The floor, and the reasons why something never runs.
    table, line = {"api.s": [10, 9, 4, 3]}, [(("api.s", 3, 0), "spare+2")]
    text = {"api.s": ["", "", "        nop"]}
    assert report.judge({"floor": {"instructions": 90, "branch ways": 75}, "never": {"api.s": {"spare+2": "why"}}, "one way": {}}, table, line, [], text) == []
    for name, never, one_way in ("never", line, []), ("one way", [], [(*line[0], "always taken")]):
        reason = {"api.s": {"spare+2": "why"}}
        assert report.judge({**FLOOR, name: reason}, table, never, one_way, text) == []
        assert "no reason" in report.judge(FLOOR, table, never, one_way, text)[0]
        assert "has a reason" in report.judge({**FLOOR, name: reason}, table, [], [], text)[0]
        said = report.judge({**FLOOR, name: {"api.s": {"spare": "why"}}}, table, never, one_way, text)
        assert "no reason" in said[0] and "has a reason" in said[1]         # a name is not for all that follows it
    said = report.judge({**FLOOR, "floor": {"instructions": 90.1, "branch ways": 75.1}}, table, [], [], text)
    assert [each.split(":")[0] for each in said] == ["instructions", "branch ways"]


def test_only_runs_of_the_engine_count(built):
    """Wherever it lies; but not with a fault in an operand or in a table."""
    tree, _, image = built
    assert image.data == (ROOT / "build/6502/core.bin").read_bytes()        # the marks change nothing
    assert image.is_of(image.data) and image.is_of(report.place.place(image.rel, 0x1000, 0x7000, 0x8000, 0x60))
    for name, offset in ("table_clock", 1), ("MARGIN_LOW", 0), ("search", 0):
        fault = bytearray(image.data)
        fault[next(at for at, label in image.labels if label == name) + offset] ^= 1
        assert not image.is_of(bytes(fault)), name


def test_both_ways_of_a_branch_are_told_apart(built, tmp_path):
    """The usual simulator has nothing of this: without -DCOVERAGE there is no code for it."""
    _, _, image = built
    runs = seen(built, tmp_path / "runs", "new\nposition startpos moves e2e4\ngo nodes 5\n")
    flags = {runs[code] for at, code in image.code.items() if image.data[at] in report.BRANCHES and code in runs}
    assert flags == {report.RAN | report.TAKEN, report.RAN | report.NOT_TAKEN, report.RAN | report.TAKEN | report.NOT_TAKEN}
    assert {runs[code] for at, code in image.code.items() if image.data[at] not in report.BRANCHES and code in runs} == {report.RAN}
