"""The network evaluation: its gradients, its integers in Python and in C, fitting it to the 6502
core and tuning it by games."""
import subprocess
import sys

import numpy as np
import pytest

from test_perft import CORE

sys.path.insert(0, str(CORE / "train"))
import dataset  # noqa: E402
import fit_net  # noqa: E402
import port_net  # noqa: E402
import tune_net  # noqa: E402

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
def test_fast_gradient_matches_the_plain_one(hidden, records):
    rng = np.random.default_rng(hidden)
    chosen, flip = rng.choice(len(records), 1000), rng.integers(0, 2, 1000, np.uint8)
    own, net = rng.random(len(records)).astype(np.float32), fit_net.start(hidden, rng)
    fast = np.empty(771 * hidden + 1, np.float32)
    fit_net.fast_gradient()(hidden, 1000, records, own, chosen, flip, fit_net.flat(net), fast)
    x = fit_net.inputs(records["board"][chosen]).reshape(-1, 96, 8)
    x[flip == 1] = x[flip == 1, :, ::-1]
    _, plain = fit_net.loss_and_gradient(net, x.reshape(-1, 768), records["side"][chosen] == 1,
                                         own[chosen])
    for a, b in zip(fit_net.views(fast, hidden), plain, strict=True):
        assert np.abs(a - b).max() <= 1e-3 * np.abs(b).max()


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
    assert fit_net.read_comment(tmp_path / "weights.h") == ["a comment 1, {2}"]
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


# ---- after training ----

@pytest.fixture(scope="module")
def net():
    return fit_net.read_header(CORE / "model/net8_weights.h")


def gen_tables(weights, folder):
    folder.mkdir()
    (folder / "net8_weights.h").write_text(fit_net.header(weights, []))
    subprocess.run(["cc", "-std=c99", f"-I{folder}", f"-I{CORE / 'build'}",
                    CORE / "6502/gen_tables.c", "-o", folder / "gen"], check=True)
    return subprocess.run([folder / "gen", "tables"], capture_output=True, text=True)


def test_a_net_is_ported(net, played, records, tmp_path):
    """Units in another order score the same; a net gen_tables.c refuses is repaired."""
    data = dataset.load([played])[:5000]
    mixed = [3, 6, 1, 0, 7, 2, 5, 4]
    shuffled = net._replace(weight=net.weight[:, mixed], bias=net.bias[mixed],
                            output=net.output[:, mixed])
    ordered, _ = port_net.arrange(shuffled, data)
    assert port_net.table_bytes(ordered.output) <= port_net.TABLE_BYTES
    assert np.abs(fit_net.evaluate(ordered, records) - fit_net.evaluate(net, records)).max() <= 60

    rng = np.random.default_rng(1)
    for number in range(20):        # other weights where pawns promote
        weight = net.weight.astype(int)
        for owner, seventh, last in ((0, 48, 56), (384, 8, 0)):
            weight[owner + seventh:][:8] += rng.integers(-50, 51, (8, 8))
            for kind in (1, 2, 3, 4):
                weight[owner + 64 * kind + last:][:8] += rng.integers(-50, 51, (8, 8))
        refused = net._replace(weight=np.clip(weight, -127, 127).astype(np.int8))
        said = gen_tables(refused, tmp_path / f"refused{number}").stderr
        if "too many overflows in a promotion" in said:
            break
    else:
        pytest.fail("nothing was refused")
    repaired, moved = port_net.repair(refused)
    assert moved > 0 and gen_tables(repaired, tmp_path / "repaired").returncode == 0


def test_duel_is_fair_and_sees_strength(net):
    duel = tune_net.Duel(tune_net.build())
    won, _, lost = duel.play(1, 20, 200, net, net)
    assert won == lost
    blind = net._replace(output=np.zeros_like(net.output))
    won, _, lost = duel.play(2, 20, 200, net, blind)
    assert won > 30
    assert duel.play(2, 20, 200, blind, net)[0] == lost
    duel.close()


def test_a_step_moves_every_square_of_a_piece(net):
    change = np.zeros(len(tune_net.steps()))
    change[8 * 7 + 3], change[-1] = 2, -5       # the enemy's knights, unit 3
    after = tune_net.moved(net, change)
    difference = after.weight.astype(int) - net.weight
    expected = np.clip(net.weight[448:512, 3].astype(int) + 2, -127, 127) - net.weight[448:512, 3]
    assert np.array_equal(difference[448:512, 3], expected)
    difference[448:512, 3] = 0
    assert not difference.any() and after.output_bias == net.output_bias - 5
