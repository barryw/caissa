"""The network with response curves: its gradient, its integers in Python and in C, its training."""
import subprocess
import sys

import numpy as np
import pytest

from test_perft import CORE

sys.path.insert(0, str(CORE / "train"))
import dataset  # noqa: E402
import fit_curve  # noqa: E402
import port_net  # noqa: E402
import tune_net  # noqa: E402

MODEL = CORE / "build" / "curve" / "model"


@pytest.fixture(scope="module")
def played(tmp_path_factory):
    path = tmp_path_factory.mktemp("curve") / "played.bin"
    subprocess.run(["make", "-s", "-C", str(CORE), "EVAL=curve", "build/curve/model"], check=True)
    subprocess.run([MODEL, "gen", "5", "200", "200", path], check=True)
    return path


@pytest.fixture(scope="module")
def records(played):
    data = dataset.load([played])
    return data[~dataset.is_separator(data)]


def test_python_and_c_agree_exactly(played, records, tmp_path):
    subprocess.run([MODEL, "evaluate", played, tmp_path / "scores"], check=True)
    scores = np.fromfile(tmp_path / "scores", "<i2")
    weights = fit_curve.read_header(CORE / "model" / "curve_weights.h")
    assert np.array_equal(fit_curve.evaluate(weights, records), scores)
    assert scores.min() < -300 and scores.max() > 300
    assert set(np.unique(fit_curve.king_files(records) < 4)) == {False, True}


def test_header_keeps_the_weights(tmp_path):
    values = fit_curve.start(np.random.default_rng(1))
    weights = fit_curve.quantise(values)
    (tmp_path / "weights.h").write_text(fit_curve.header(weights, ["a comment 1, {2}"]))
    assert fit_curve.read_comment(tmp_path / "weights.h") == ["a comment 1, {2}"]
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


def test_tuning_plays_the_curves():
    weights = fit_curve.read_header(CORE / "model" / "curve_weights.h")
    duel = tune_net.Duel(tune_net.build(curve=True))
    won, _, lost = duel.play(1, 10, 200, weights, weights)
    assert won == lost
    blind = weights._replace(whole=np.zeros_like(weights.whole),
                             half=np.zeros_like(weights.half))
    assert duel.play(2, 10, 200, weights, blind)[0] == 20
    duel.close()


def test_every_promotion_fits_the_log_of_an_update():
    """In all four views: each side may see the files exchanged."""
    weights = fit_curve.read_header(CORE / "model" / "curve_weights.h")
    assert port_net.repair(weights, port_net.EITHER_VIEW)[1] == 0
