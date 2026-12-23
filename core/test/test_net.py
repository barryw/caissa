"""The network evaluation: its gradients, and its integers in Python and in C."""
import subprocess
import sys

import numpy as np
import pytest

from test_perft import CORE

sys.path.insert(0, str(CORE / "train"))
import dataset  # noqa: E402
import fit_net  # noqa: E402

SIZES = (8, 16)


def binary(hidden):
    return CORE / "build" / f"net{hidden}" / "model"


@pytest.fixture(scope="module", autouse=True)
def built():
    for hidden in SIZES:
        subprocess.run(["make", "-s", "-C", str(CORE), f"EVAL=net{hidden}",
                        str(binary(hidden).relative_to(CORE))], check=True)


@pytest.fixture(scope="module")
def played(tmp_path_factory):
    """At least 10,000 positions of quick self-play."""
    path = tmp_path_factory.mktemp("net") / "played.bin"
    subprocess.run([binary(8), "gen", "5", "500", "200", path], check=True)
    return path


@pytest.fixture(scope="module")
def records(played):
    data = dataset.load([played])
    return data[~dataset.is_separator(data)]


@pytest.mark.parametrize("hidden", SIZES)
def test_gradient_matches_finite_differences(hidden, records):
    """Along random directions through each parameter, in 64 bits. The step is too
    small to push more than a stray unit over a corner of the activation."""
    rng = np.random.default_rng(hidden)
    some = records[rng.choice(len(records), 200, replace=False)]
    assert 0 < some["side"].sum() < len(some)
    x, black = fit_net.inputs(some["board"]).astype(float), some["side"] == 1
    target = rng.random(len(some))
    net = fit_net.Net(*(p.astype(float) for p in fit_net.start(hidden, rng)))
    _, gradient = fit_net.loss_and_gradient(net, x, black, target)
    step = 1e-6
    for i, part in enumerate(net):
        for _ in range(5):
            direction = rng.normal(size=part.shape)
            losses = [fit_net.loss_and_gradient(
                          net._replace(**{net._fields[i]: part + sign * step * direction}),
                          x, black, target)[0] for sign in (1, -1)]
            numeric, exact = (losses[0] - losses[1]) / (2 * step), np.sum(gradient[i] * direction)
            assert abs(numeric - exact) <= 1e-4 * abs(numeric), net._fields[i]


@pytest.mark.parametrize("hidden", SIZES)
def test_python_and_c_agree_exactly(hidden, played, records, tmp_path):
    subprocess.run([binary(hidden), "evaluate", played, tmp_path / "scores"], check=True)
    scores = np.fromfile(tmp_path / "scores", "<i2")
    weights = fit_net.read_header(CORE / "model" / f"net{hidden}_weights.h")
    assert len(scores) == len(records) >= 10_000
    assert np.array_equal(fit_net.evaluate(weights, records), scores)
    for side in (0, 1):
        part = scores[records["side"] == side]
        assert part.min() < -300 and part.max() > 300


@pytest.mark.parametrize("hidden", SIZES)
def test_header_keeps_the_weights(hidden, tmp_path):
    rng = np.random.default_rng(1)
    net = fit_net.start(hidden, rng)
    net.v[0], net.v[-1] = 99, -99       # beyond the range, so quantise limits them
    weights = fit_net.quantise(net)
    assert weights.output.max() == 127 and weights.output.min() == -127
    (tmp_path / "weights.h").write_text(fit_net.header(weights, ["a comment 1, {2}"]))
    for a, b in zip(weights, fit_net.read_header(tmp_path / "weights.h"), strict=True):
        assert np.array_equal(a, b)


def test_training_learns_and_quantises(records):
    """Scores of the engine that played the games are learnt far better than by a
    constant, and rounding the weights costs little."""
    target = fit_net.sigmoid(records["score"] / 225).astype(np.float32)
    net = fit_net.train(records, target, 8, epochs=30, batch=256, rate=.01, seed=1)
    own = np.where(records["side"] == 1, 1 - target, target)
    entropy = fit_net.log_loss(own, own)
    constant = fit_net.log_loss(np.full_like(own, own.mean()), own) - entropy
    floating = fit_net.log_loss(fit_net.predict(net, records), own) - entropy
    integer = fit_net.log_loss(
        fit_net.sigmoid(fit_net.evaluate(fit_net.quantise(net), records) / 225), own) - entropy
    assert floating < .2 * constant
    assert abs(integer - floating) < .02 * constant
