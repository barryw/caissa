"""The finished 6502 core plays exactly as the model does: whole searches. Longer: make test-exact."""
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor

import pytest

from exact import ask, compare
from test_shadow import BUILD, CORE, MOST_MOVES, POSITIONS, RARE_LINES, altered, bare_kings, make, symbols

MODEL = CORE / "build/net8/model"
# Nf7 mates at 100 half-moves; with 330 moves of storage Black's queens have no room, and it is a draw.
MATE_AT_100 = "fen 2qqQ1qk/q1R3nr/rqb5/1qn1N3/1q1qb1q1/8/8/2K5 w - - 99 1"
MARGIN = "MARGIN_LOW"


def agrees(result, lines):
    assert result.returncode == 0, result.stderr
    assert result.stdout.count("before") == lines


@pytest.fixture(scope="module")
def image():
    made = make("core-image", "build/6502/core_sim", MODEL.relative_to(CORE))
    assert made.returncode == 0, made.stdout + made.stderr
    return BUILD / "core"


def test_it_searches_as_the_model_does(image):
    """60 positions of games, then some that games seldom show."""
    jobs = [(POSITIONS[:180:6], "200", 0xAA), (POSITIONS[3:180:6], "200", 0x55),
            (RARE_LINES[::3] + bare_kings(8, 3) + [MOST_MOVES], "1,2,3,60", 0xAA)]
    with ThreadPoolExecutor() as pool:
        results = list(pool.map(lambda i: compare(image, *jobs[i][:2], f"test{i}", jobs[i][2]), range(3)))
    for (lines, *_), result in zip(jobs, results):
        agrees(result, len(lines))
        stack, polls = map(int, re.search(r"^stack (\d+) polls (\d+)", result.stdout, re.M).groups())
        assert stack <= 48 and polls <= 50000


def both(image, lines, program="core_sim"):
    """The core's answers, which but for the cycles are the model's."""
    core = ask([BUILD / program, image], lines)
    assert [answer.split(" cycles")[0] for answer in core] == ask([MODEL], lines)
    return core


def test_node_and_depth_limits(image):
    lines = ["new"]
    for position in [*POSITIONS[:3], "fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", "fen 7k/6Q1/6K1/8/8/8/8/8 b - - 0 1"]:
        lines.append(f"position {position}")
        lines += [f"go nodes {n}" for n in (1, 2, 3)] + [f"go nodes 0 depth {n}" for n in (1, 2, 3)]
    core = both(image, lines)
    assert core[18].startswith("move 0000 score 0 nodes 0 depth 0")
    assert core[24].startswith("move 0000 score -30000 nodes 0 depth 0")


def test_a_game_with_what_the_searches_before_left(image):
    lines, moves = ["new"], []
    for _ in range(20):
        lines += ["position startpos" + " moves " * bool(moves) + " ".join(moves), "go nodes 250"]
        moves.append(ask([MODEL], lines)[-1].split()[1])
    both(image, lines)


def test_a_stop_after_some_cycles(image):
    lines = ["new", f"position {POSITIONS[1]}"]
    limits = (1, 20000, 60000, 300000, 1000000)
    answers = [a.split() for a in ask([BUILD / "core_sim", image],
                                      lines + [f"go nodes 0 cycles {c}" for c in limits])]
    legal = {a.split()[1] for a in ask([MODEL], lines + ["go nodes 0 depth 1"])}
    assert legal and all(a[1] != "0000" for a in answers)
    for limit, answer in zip(limits, answers):
        assert 0 <= int(answer[9]) - limit < 50000 + 50000 * (limit < 50000), answer


@pytest.mark.parametrize("name, variables", [("tt0", ("TT_KB=0",)), ("small", ("STORAGE_MOVES=330",))])
def test_other_sizes(tmp_path, name, variables):
    made = make("core-image", f"build/6502/core_sim-{name}", f"IMAGE={tmp_path}", *variables)
    assert made.returncode == 0, made.stdout + made.stderr
    lines = [MATE_AT_100, *POSITIONS[1:200:20], *RARE_LINES[40:50]]
    agrees(compare(tmp_path / "core", lines, "100", name, 0xAA, f"core_sim-{name}"), len(lines))
    if name == "small":
        answer, = ask([BUILD / "core_sim-small", tmp_path / "core"],
                      ["new", f"position {MATE_AT_100}", "go nodes 0 depth 1"])
        assert "score 0 " in answer                 # with room it is 29999


def test_a_wrong_margin_is_noticed(image, tmp_path):
    copy = altered(image, tmp_path, symbols(image)[MARGIN], 4)
    result = compare(copy, POSITIONS[:60], "300", "margin", 0xAA)
    assert result.returncode == 1 and "the core differs from the model" in result.stderr
