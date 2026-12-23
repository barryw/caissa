"""The hand evaluation's features, from `model features` to fitted weights."""
import re
import subprocess
import sys

import numpy as np
import pytest

from test_perft import CORE

sys.path.insert(0, str(CORE / "train"))
import dataset  # noqa: E402
import fit_hand  # noqa: E402


@pytest.fixture(scope="module")
def hand():
    subprocess.run(["make", "-s", "-C", str(CORE), "EVAL=hand", "build/hand/model"], check=True)
    return CORE / "build" / "hand" / "model"


@pytest.fixture(scope="module")
def played(hand, tmp_path_factory):
    """At least 10,000 positions of quick self-play."""
    path = tmp_path_factory.mktemp("hand") / "played.bin"
    subprocess.run([hand, "gen", "5", "500", "200", path], check=True)
    return path


def shipped_weights():
    text = (CORE / "model" / "hand_weights.h").read_text().split("WEIGHT", 1)[1]
    return np.array([(int(a), int(b)) for a, b in re.findall(r"\{(-?\d+),(-?\d+)\}", text)])


def test_exported_features_times_weights_is_the_evaluation(hand, played, tmp_path):
    records = dataset.load([played])
    records = records[~dataset.is_separator(records)]
    subprocess.run([hand, "features", played, tmp_path / "features"], check=True)
    features = fit_hand.Features(tmp_path / "features")
    assert len(features) == len(records) >= 10_000
    scores = np.clip(fit_hand.score(features, shipped_weights()), -10000, 10000)
    assert np.abs(scores - features.eval).max() < 1.01      # .01 for 32-bit floats
    assert np.abs(features.eval).max() > 300 and (features.eval < 0).any()


def test_groups_cover_the_features(hand):
    groups = fit_hand.feature_groups(hand)
    assert sum(n for _, n in groups) == len(shipped_weights())
    assert [name for name, _ in groups[:6]] == [
        f"{piece}_square" for piece in ("pawn", "knight", "bishop", "rook", "queen", "king")]


def test_bad_input_is_an_error(hand, played, tmp_path):
    data = played.read_bytes()
    cases = {"short": data[:50], "side": data[:32] + b"\2" + data[33:36], "empty board": bytes(36)}
    for name, content in cases.items():
        (tmp_path / name).write_bytes(content)
        result = subprocess.run([hand, "features", tmp_path / name, tmp_path / f"{name}.out"],
                                capture_output=True, text=True)
        assert result.returncode == 1 and result.stderr, name
        assert not list(tmp_path.glob(f"{name}.out*")), name     # so that a retry can write


def test_features_leave_an_existing_file_alone(hand, played, tmp_path):
    (tmp_path / "out").write_text("keep")
    result = subprocess.run([hand, "features", played, tmp_path / "out"],
                            capture_output=True, text=True)
    assert result.returncode == 1 and "exists" in result.stderr
    assert [p.name for p in tmp_path.iterdir()] == ["out"]
    assert (tmp_path / "out").read_text() == "keep"


def test_usage_names_features(hand):
    result = subprocess.run([hand, "nonsense"], capture_output=True, text=True)
    assert result.returncode == 2 and "features [IN OUT]" in result.stderr


def test_fit_recovers_known_weights(hand, played, tmp_path):
    """Targets made from chosen weights lead back to them."""
    groups = fit_hand.feature_groups(hand)
    size = sum(n for _, n in groups)
    records = dataset.load([played])
    features = fit_hand.extract(hand, records[~dataset.is_separator(records)])
    true = np.zeros((size, 2))
    for piece, value in enumerate(((.4, .6), (1.2, 1.1), (1.3, 1.3), (2, 2.4), (4, 4.5))):
        true[piece * 64:piece * 64 + 64] = value
    target = fit_hand.sigmoid(fit_hand.score(features, true))
    found = fit_hand.fit(features, target, fit_hand.penalty(groups, 1e-3)).reshape(2, -1).T
    material = np.array([found[i * 64:i * 64 + 64].mean(axis=0) for i in range(5)])
    assert np.allclose(fit_hand.score(features, found), fit_hand.score(features, true), atol=.05)
    assert np.allclose(material, true[:320:64], atol=.1)


def test_positions_with_a_bare_king_are_left_out():
    def record(**squares):
        codes = np.zeros(64, np.uint8)
        for square, code in squares.items():
            codes[(int(square[1]) - 1) * 8 + "abcdefgh".index(square[0])] = code
        return codes[::2] | codes[1::2] << 4

    records = np.zeros(4, dataset.RECORD)
    records["board"] = [record(e1=6, e8=14, d1=5), record(e1=6, e8=14, d8=13),
                        record(e1=6, e8=14, a2=1, h7=9), record(e1=6, e8=14, a2=1, a8=12)]
    records["score"] = [1, 2, 3, 4]
    assert fit_hand.contested(records)["score"].tolist() == [3, 4]


def test_loss_of_a_certain_prediction_is_finite():
    certain = np.array([0, 1], np.float32)
    assert 0 <= fit_hand.log_loss(certain, np.array([0., 1.])) < 1e-6
    assert 10 < fit_hand.log_loss(certain, np.array([1., 0.])) < 30


def test_scale_is_the_one_that_made_the_results():
    rng = np.random.default_rng(3)
    records = np.zeros(200_000, dataset.RECORD)
    records["score"] = rng.integers(-800, 800, len(records))
    records["result"] = 2 * (rng.random(len(records)) < fit_hand.sigmoid(records["score"] / 240))
    records["score"][:100] = 29_990         # mates are left out
    records["result"][:100] = 0
    assert abs(fit_hand.best_scale(records) - 240) <= 15
