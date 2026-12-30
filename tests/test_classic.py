"""Caïssa Classic, the evaluation without a network: that the build keeps the two evaluations apart, and its
features, from `model features` to fitted weights. Its engine for the 6502 has the tests of the network's: see
CORE_CLASSIC in the Makefile."""
import os
import re
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/train"))
import dataset  # noqa: E402
import fit_classic  # noqa: E402


def make(*arguments):
    return subprocess.run(["make", "-s", "-C", str(ROOT), *arguments], capture_output=True, text=True)


@pytest.fixture(scope="module")
def classic():
    made = make("EVAL=classic", "build/classic/model")
    assert made.returncode == 0, made.stderr
    return ROOT / "build/classic/model"


def answer(model):
    text = "position fen 4k3/pppppppp/8/8/8/8/PPPPPPPP/4KN2 w - - 0 1\ngo nodes 1\nquit\n"
    return subprocess.run([model], input=text, capture_output=True, text=True, check=True).stdout



@pytest.mark.parametrize("name", ["", "seed", "curve classic", "Classic"])
def test_another_evaluation_is_an_error(name):
    made = make(f"EVAL={name}", "help")
    assert made.returncode and "EVAL is curve or classic" in made.stderr


@pytest.mark.parametrize("target", ["release", "game-plus4", "smoke-plus4", "sim6502-suites"])
def test_what_is_not_made_of_classic_says_so(target):
    made = make("EVAL=classic", target)
    assert made.returncode and "there is none with EVAL=classic yet" in made.stderr


def test_nothing_of_the_network_is_in_the_image():
    """Neither a name of its own in the map nor a part of its tables in the bytes; and the other way round."""
    for evaluation in ("curve", "classic"):
        made = make("image", f"EVAL={evaluation}")
        assert made.returncode == 0, made.stderr
    network, classic = ROOT / "build/6502", ROOT / "build/classic/6502"
    size = 14336 + 8192                         # code, fixed tables, evaluation: game.s and the book are for both

    def names(directory, source):
        labels = re.findall(r"^([a-z_]\w*):", (ROOT / "src" / source).read_text(), re.M)
        tables = re.findall(r"^\s+\.globl (\w+)$", (directory / "tables.s").read_text(), re.M)
        return set(labels), set(tables)

    def symbols(directory):
        return {line.split()[2] for line in (directory / "core.sym").read_text().splitlines()}
    for ours, theirs, source, other in ((classic, network, "eval_classic.s", "eval.s"),
                                        (network, classic, "eval.s", "eval_classic.s")):
        (code, tables), (their_code, their_tables) = names(ours, source), names(theirs, other)
        assert len(code) > 10 and len(their_code) > 10 and len(their_tables - tables) > 5
        assert code <= symbols(ours) and not symbols(ours) & ((their_code - code) | (their_tables - tables))
        image, evaluation = (ours / "core.bin").read_bytes()[:size], (theirs / "core.bin").read_bytes()[14336:size]
        for at in range(0, len(evaluation) - 32, 32):
            piece = evaluation[at:at + 32]
            assert len(set(piece)) < 8 or piece not in image, (source, at)


def test_the_tournament_program_has_the_book_of_classic():
    """And that is what Classic's model makes: nothing of the network, whose own book is another."""
    made = make("EVAL=classic", "tournament", "TOURNAMENT_FILE=caissa.prg", "build/classic/model")
    assert made.returncode == 0, made.stderr
    program = (ROOT / "build/classic/tournament/caissa.prg").read_bytes()
    book, network = ((ROOT / "src" / name).read_bytes() for name in ("book_classic.bin", "book.bin"))
    assert book in program and network not in program and b"CLASSIC" in program.upper()
    script = "import make_book, sys; sys.stdout.buffer.write(make_book.pack(make_book.build()))"
    again = subprocess.run([sys.executable, "-c", script], cwd=ROOT / "tools/train", capture_output=True, check=True,
                           env={**os.environ, "EVAL": "classic"})
    assert again.stdout == book


def test_one_evaluation_is_never_taken_for_the_other(classic):
    """curve, classic, curve, without cleaning: the first and the third are the same files."""
    assert make("image", "build/curve/model").returncode == 0
    files = [ROOT / "build/6502/core.bin", ROOT / "build/6502/tables.s", ROOT / "build/curve/model"]
    before = [path.read_bytes() for path in files]
    assert make("EVAL=classic", "image", "build/classic/model").returncode == 0
    assert make("image", "build/curve/model").returncode == 0
    assert [path.read_bytes() for path in files] == before
    assert answer(classic) != answer(ROOT / "build/curve/model")


# ---- features and weights ----

@pytest.fixture(scope="module")
def played(classic, tmp_path_factory):
    """At least 10,000 positions of quick self-play."""
    path = tmp_path_factory.mktemp("classic") / "played.bin"
    subprocess.run([classic, "gen", "5", "500", "200", path], check=True)
    return path


def shipped_weights():
    text = (ROOT / "model" / "classic_weights.h").read_text().split("WEIGHT", 1)[1]
    return np.array([(int(a), int(b)) for a, b in re.findall(r"\{(-?\d+),(-?\d+)\}", text)])


def test_exported_features_times_weights_is_the_evaluation(classic, played, tmp_path):
    records = dataset.load([played])
    records = records[~dataset.is_separator(records)]
    subprocess.run([classic, "features", played, tmp_path / "features"], check=True)
    features = fit_classic.Features(tmp_path / "features")
    assert len(features) == len(records) >= 10_000
    scores = np.clip(fit_classic.score(features, shipped_weights()), -10000, 10000)
    assert np.abs(scores - features.eval).max() < 1.01      # .01 for 32-bit floats
    assert np.abs(features.eval).max() > 300 and (features.eval < 0).any()


def test_groups_cover_the_features(classic):
    groups = fit_classic.feature_groups(classic)
    assert sum(n for _, n in groups) == len(shipped_weights())
    assert [name for name, _ in groups[:6]] == [
        f"{piece}_square" for piece in ("pawn", "knight", "bishop", "rook", "queen", "king")]


def test_bad_input_is_an_error(classic, played, tmp_path):
    data = played.read_bytes()
    cases = {"short": data[:50], "side": data[:32] + b"\2" + data[33:36], "empty board": bytes(36)}
    for name, content in cases.items():
        (tmp_path / name).write_bytes(content)
        result = subprocess.run([classic, "features", tmp_path / name, tmp_path / f"{name}.out"],
                                capture_output=True, text=True)
        assert result.returncode == 1 and result.stderr, name


def test_fit_recovers_known_weights(classic, played, tmp_path):
    """Targets made from chosen weights lead back to them."""
    groups = fit_classic.feature_groups(classic)
    size = sum(n for _, n in groups)
    records = dataset.load([played])
    features = fit_classic.extract(classic, records[~dataset.is_separator(records)])
    true = np.zeros((size, 2))
    for piece, value in enumerate(((.4, .6), (1.2, 1.1), (1.3, 1.3), (2, 2.4), (4, 4.5))):
        true[piece * 64:piece * 64 + 64] = value
    target = fit_classic.sigmoid(fit_classic.score(features, true))
    found = fit_classic.fit(features, target, fit_classic.penalty(groups, 1e-3)).reshape(2, -1).T
    material = np.array([found[i * 64:i * 64 + 64].mean(axis=0) for i in range(5)])
    assert np.allclose(fit_classic.score(features, found), fit_classic.score(features, true), atol=.05)
    assert np.allclose(material, true[:320:64], atol=.1)


def test_loss_of_a_certain_prediction_is_finite():
    certain = np.array([0, 1], np.float32)
    assert 0 <= fit_classic.log_loss(certain, np.array([0., 1.])) < 1e-6
    assert 10 < fit_classic.log_loss(certain, np.array([1., 0.])) < 30


def test_scale_is_the_one_that_made_the_results():
    rng = np.random.default_rng(3)
    records = np.zeros(200_000, dataset.RECORD)
    records["score"] = rng.integers(-800, 800, len(records))
    records["result"] = 2 * (rng.random(len(records)) < fit_classic.sigmoid(records["score"] / 240))
    records["score"][:100] = 29_990         # mates are left out
    records["result"][:100] = 0
    assert abs(fit_classic.best_scale(records) - 240) <= 15


def test_target_is_the_result_and_more_of_the_search_score():
    records = np.zeros(3, dataset.RECORD)
    records["result"], records["score"] = [2, 1, 0], [0, 0, 20_000]
    assert np.allclose(fit_classic.targets(records, 200), [0.4 + 0.3, 0.2 + 0.3, 0.6], atol=1e-6)


def test_the_command_writes_a_weight_for_each_feature(classic, played, tmp_path):
    out = tmp_path / "classic_weights.h"
    subprocess.run([sys.executable, ROOT / "tools/train/fit_classic.py", played, "--out", out, "--note", "a test", "--model", classic],
                   check=True, capture_output=True)
    text = out.read_text()
    assert f"WEIGHT[{len(shipped_weights())}][2]" in text and text.count("{") == 1 + len(shipped_weights())
    queens = re.findall(r"\{(-?\d+),", text.split("/* queen_square */")[1])[:64]
    assert abs(np.mean([int(q) for q in queens]) - fit_classic.QUEEN) < 1      # the unit is held


def test_the_unit_does_not_grow_from_round_to_round():
    """A fit to its own scores blows the unit up, until the sums do not fit the 6502. The queen's value holds it."""
    groups = [("pawn_square", 64), ("queen_square", 64), ("passed", 1)]
    free = np.concatenate([np.full(64, 70.), np.full(64, 1410.), [35.], np.full(64, 140.), np.full(64, 705.), [282.]])
    held = fit_classic.hold_unit(free, groups).reshape(2, -1)
    queen = fit_classic.QUEEN
    assert np.isclose(held[0, 64:128].mean(), queen) and np.isclose(held[1, 64:128].mean(), queen / 2)
    assert np.allclose(held.ravel() / free, queen / 1410)


# ---- the kernel for the 6502, of which only the cost is wanted ----

EDGES = """startpos
fen 4k3/8/8/8/8/8/8/4K3 w - - 0 1
fen R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1
fen Kbnn1kb1/PP1q4/q4q2/2q4q/4q3/1q4q1/3q4/r6r b - - 0 1
fen 4k3/8/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1
fen 4knnn/nnnnnnn1/8/8/8/8/1NNNNNNN/NNN1K3 w - - 0 1
fen 2b1kb2/bbbbbbbb/8/8/8/8/BBBBBBBB/2B1KB2 w - - 0 1
fen r3k2r/rrrrrrrr/8/8/8/8/RRRRRRRR/R3K2R b - - 0 1
fen 4k3/8/P7/P6p/P6p/P6p/P6p/4K3 w - - 0 1
fen n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1
"""


@pytest.fixture(scope="module")
def kernels():
    made = make("EVAL=classic", "kernels")
    assert made.returncode == 0, made.stderr
    return ROOT / "build/classic"


def cost(kernels, entries, kernel, positions, nodes):
    return subprocess.run([kernels / f"timing-{entries}", kernel, positions, str(nodes)], capture_output=True, text=True)


@pytest.mark.parametrize("entries", [32, 64])
def test_the_kernel_does_what_the_model_does(kernels, tmp_path, entries):
    """The state after every update and the score of every evaluation, and scores beyond those of play."""
    text = EDGES + (ROOT / "tests/positions.txt").read_text()
    (tmp_path / "positions").write_text(text)
    result = cost(kernels, entries, kernels / f"kernel-{entries}", tmp_path / "positions", 40)
    assert result.returncode == 0, result.stderr
    assert f"{len(text.splitlines())} positions" in result.stdout


@pytest.mark.parametrize("wrong, offset", [("state", 0x34), ("score", 0x1402)])
def test_a_wrong_kernel_is_noticed(kernels, tmp_path, wrong, offset):
    """One entry off by one, of a pawn on e4 and of a knight with two moves. The tables are 4 KB after the code."""
    program = bytearray((kernels / "kernel-64.bin").read_bytes())
    program[0x1000 + offset] ^= 1
    (tmp_path / "kernel.bin").write_bytes(program)
    (tmp_path / "kernel.sym").write_text((kernels / "kernel-64.sym").read_text())
    (tmp_path / "positions").write_text("startpos\n")
    bad = cost(kernels, 64, tmp_path / "kernel", tmp_path / "positions", 200)
    assert bad.returncode == 1 and f"kernel's {wrong} is wrong near" in bad.stderr
