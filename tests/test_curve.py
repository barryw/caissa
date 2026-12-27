"""The network with response curves: its gradient, its integers in Python and in C, its training."""
import hashlib
import subprocess
import sys

import numpy as np
import pytest

from test_perft import ROOT

sys.path.insert(0, str(ROOT / "tools/train"))
import dataset  # noqa: E402
import fit_curve  # noqa: E402
import port_net  # noqa: E402

MODEL = ROOT / "build" / "curve" / "model"


@pytest.fixture(scope="module")
def played(tmp_path_factory):
    path = tmp_path_factory.mktemp("curve") / "played.bin"
    subprocess.run(["make", "-s", "-C", str(ROOT), "build/curve/model"], check=True)
    subprocess.run([MODEL, "gen", "5", "200", "200", path], check=True)
    return path


@pytest.fixture(scope="module")
def records(played):
    data = dataset.load([played])
    return data[~dataset.is_separator(data)]


def test_python_and_c_agree_exactly(played, records, tmp_path):
    subprocess.run([MODEL, "evaluate", played, tmp_path / "scores"], check=True)
    scores = np.fromfile(tmp_path / "scores", "<i2")
    weights = fit_curve.read_header(ROOT / "model" / "curve_weights.h")
    assert np.array_equal(fit_curve.evaluate(weights, records), scores)
    assert scores.min() < -300 and scores.max() > 300
    assert set(np.unique(fit_curve.king_files(records) < 4)) == {False, True}


def test_bad_input_is_an_error(played, tmp_path):
    data = played.read_bytes()
    cases = {"short": data[:50], "side": data[:32] + b"\2" + data[33:36], "empty board": bytes(36)}
    for name, content in cases.items():
        (tmp_path / name).write_bytes(content)
        result = subprocess.run([MODEL, "evaluate", tmp_path / name, tmp_path / f"{name}.out"],
                                capture_output=True, text=True)
        assert result.returncode == 1 and result.stderr, name
        assert not list(tmp_path.glob(f"{name}.out*")), name     # so that a retry can write


def test_evaluate_leaves_an_existing_file_alone(played, tmp_path):
    (tmp_path / "out").write_text("keep")
    result = subprocess.run([MODEL, "evaluate", played, tmp_path / "out"],
                            capture_output=True, text=True)
    assert result.returncode == 1 and "exists" in result.stderr
    assert [p.name for p in tmp_path.iterdir()] == ["out"]
    assert (tmp_path / "out").read_text() == "keep"


def test_an_unknown_command_shows_the_usage():
    result = subprocess.run([MODEL, "nonsense"], capture_output=True, text=True)
    assert result.returncode == 2 and "evaluate IN OUT" in result.stderr


def test_header_keeps_the_weights(tmp_path):
    values = fit_curve.start(np.random.default_rng(1))
    weights = fit_curve.quantise(values)
    (tmp_path / "weights.h").write_text(fit_curve.header(weights, ["a comment 1, {2}"]))
    assert " * a comment 1, {2}\n" in (tmp_path / "weights.h").read_text()
    for a, b in zip(weights, fit_curve.read_header(tmp_path / "weights.h"), strict=True):
        assert np.array_equal(a, b)


def test_gradient_matches_finite_differences(records):
    """Along random directions through each parameter: in 32 bits, so with a wide step, and only
    as near as the corners of the curves allow."""
    rng, gradient = np.random.default_rng(2), fit_curve.fast_gradient()
    n = 4000
    chosen = rng.choice(len(records), n)
    own, flip = rng.random(len(records)).astype(np.float32), rng.integers(0, 2, n, np.uint8)
    view, values = rng.integers(0, 4, n, np.uint8), fit_curve.start(rng)
    fit_curve.views(values).f[:] = rng.uniform(-.5, .5, (8, fit_curve.KNOTS))

    def at(v):
        v, out = v.astype(np.float32), np.empty(len(v), np.float32)
        return gradient(n, records, own, chosen, flip, view, 0, v, out), out

    exact = at(values)[1]
    for part in fit_curve.Net._fields:
        move = np.zeros_like(values)
        here = getattr(fit_curve.views(move), part)
        here[...] = np.sign(getattr(fit_curve.views(exact), part))      # uphill, so not near 0
        step = 2e-3 / max(1, np.sqrt(np.count_nonzero(here) / 8))
        numeric = (at(values + step * move)[0] - at(values - step * move)[0]) / (2 * step)
        assert abs(numeric - exact @ move) <= .05 * abs(numeric), part


def test_training_rounds_as_it_did_for_the_delivered_net(records):
    """To the bit, with any compiler: otherwise the command in curve_weights.h makes another net. The digest is of
    the build that made it, clang with -ffast-math on a Mac."""
    values = fit_curve.train(records, fit_curve.own_target(records, .4), 10, 256, .001, 1, 3e-4)
    assert hashlib.sha256(values.tobytes()).hexdigest() == "8163f6f912fdd7b9f023c22e078e59141a6ea2a5d5ed74c7379b1b1d459b724e"


def test_half_tables_stay_on_one_side():
    """What a table for sums from 0 on cannot hold is taken out while training goes on."""
    values = fit_curve.start(np.random.default_rng(1))
    f = fit_curve.views(values).f
    f[4, :9] = .1, .3, 0, .2, .2, .2, .2, .2, .4        # ends above its start, dips below
    f[5, :9] = -.1, -.3, 0, -.2, -.2, -.2, -.2, -.2, -.4
    before = f.copy()
    fit_curve.limit(values)
    assert f[4, 2] == f[4, 0] and f[5, 2] == f[5, 0]
    f[4:6, 2] = before[4:6, 2]
    assert np.array_equal(f, before)


def test_training_learns_and_quantises(records):
    own = fit_curve.own_target(records, 0)
    values = fit_curve.train(records, own, epochs=30, batch=256, rate=.01, seed=1, penalty=3e-4)
    entropy = fit_curve.log_loss(own, own)
    constant = fit_curve.log_loss(np.full_like(own, own.mean()), own) - entropy
    floating = fit_curve.loss(values, records, own) - entropy
    integer = fit_curve.log_loss(fit_curve.sigmoid(
        fit_curve.evaluate(fit_curve.quantise(values), records) / fit_curve.SCALE), own) - entropy
    assert floating < .2 * constant
    assert abs(integer - floating) < .02 * constant


def test_loss_of_a_certain_prediction_is_finite():
    certain = np.array([0, 1], np.float32)
    assert 0 <= fit_curve.log_loss(certain, np.array([0., 1.])) < 1e-6
    assert 10 < fit_curve.log_loss(certain, np.array([1., 0.])) < 30


def test_every_promotion_fits_the_log_of_an_update():
    """In all four views: each side may see the files exchanged."""
    weights = fit_curve.read_header(ROOT / "model" / "curve_weights.h")
    assert port_net.repair(weights)[1] == 0


def test_a_net_with_too_many_overflows_is_repaired(tmp_path):
    """What gen_tables.c refuses for its promotions it no longer does after repair."""
    def said(weights, name):
        (tmp_path / name).mkdir()
        (tmp_path / name / "curve_weights.h").write_text(fit_curve.header(weights, []))
        subprocess.run(["cc", "-std=c99", f"-I{tmp_path / name}", f"-I{ROOT / 'build'}",
                        ROOT / "src/gen_tables.c", "-o", tmp_path / name / "gen"], check=True)
        return subprocess.run([tmp_path / name / "gen", "tables"], capture_output=True, text=True).stderr

    weights = fit_curve.read_header(ROOT / "model" / "curve_weights.h")
    rng = np.random.default_rng(1)
    for number in range(20):        # other weights where pawns promote
        weight = weights.weight.astype(int)
        for owner, seventh, last in ((0, 48, 56), (384, 8, 0)):
            weight[owner + seventh:][:8] += rng.integers(-50, 51, (8, 8))
            for kind in (1, 2, 3, 4):
                weight[owner + 64 * kind + last:][:8] += rng.integers(-50, 51, (8, 8))
        refused = weights._replace(weight=np.clip(weight, -127, 127).astype(np.int8))
        if "too many overflows in a promotion" in said(refused, f"refused{number}"):
            break
    else:
        pytest.fail("nothing was refused")
    repaired, moved = port_net.repair(refused)
    assert moved > 0 and "too many" not in said(repaired, "repaired")
