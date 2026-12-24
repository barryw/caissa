#!/usr/bin/env python3
"""Train a network evaluation on self-play data.

    fit_net.py DATA... --hidden 8|16 --out net8_weights.h --note TEXT

model/eval_net.c describes the network. Its output is trained, from the view of the
side to move, to the target of fit_hand.py, by Adam with a rate that falls to 0
along half a cosine. The scale is fixed at 225, that of the last hand evaluation,
so that centipawns mean the same for both.

Weights are kept within the range of 8 bits during training and rounded at the end.
"""
import argparse
import ctypes
import re
import shlex
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dataset  # noqa: E402
from fit_hand import (SPLIT_SEED, best_scale, contested, log_loss, replace_file,  # noqa: E402
                      sigmoid, targets)

SCALE = 225
ACTIVE = 127            # integer activation of a unit that is fully on
SHIFT = 6               # NET_SHIFT of the header; the least with which PRODUCT fits bytes
OUTPUT_UNIT = ACTIVE / 2 ** SHIFT / SCALE   # an integer output weight of 1, in units of the scale
BIAS_LIMIT = 400        # centipawns
CHUNK = 65536
CODES = np.array([1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 14], np.uint8)
# White's inputs in the order in which Black sees them, and the other way round.
MIRROR = np.arange(768).reshape(2, 6, 8, 8)[::-1, :, ::-1].ravel()


class Net(NamedTuple):
    """Floating point: activations from 0 to 1, output in units of the scale."""
    w: np.ndarray       # (768, hidden)
    b: np.ndarray       # (hidden,)
    v: np.ndarray       # (2 * hidden,), the side to move first
    c: np.ndarray       # ()


class Weights(NamedTuple):
    """The integers of the header, by the names they have there."""
    weight: np.ndarray
    bias: np.ndarray
    output: np.ndarray
    output_bias: np.ndarray


def start(hidden, rng):
    return Net(rng.normal(0, .05, (768, hidden)).astype(np.float32),
               np.full(hidden, .5, np.float32),
               rng.uniform(-1, 1, 2 * hidden).astype(np.float32),
               np.zeros((), np.float32))


def inputs(boards):
    """(N, 768) inputs as White sees them: own pieces, then Black's."""
    squares = dataset.unpack(boards)
    return (squares[:, None, :] == CODES[:, None]).reshape(len(boards), 768).astype(np.float32)


def forward(net, x, black):
    """(sums, activations, output); units of the side to move first."""
    hidden = len(net.b)
    sums = (x @ np.hstack((net.w, net.w[MIRROR]))).reshape(-1, 2, hidden) + net.b
    sums[black] = sums[black, ::-1]
    sums = sums.reshape(-1, 2 * hidden)
    active = np.clip(sums, 0, 1)
    return sums, active, active @ net.v + net.c


def loss_and_gradient(net, x, black, target):
    """Mean cross-entropy, and its derivative by every parameter."""
    hidden = len(net.b)
    sums, active, z = forward(net, x, black)
    loss = np.mean(np.logaddexp(0, z) - target * z)
    dz = (sigmoid(z) - target) / len(z)
    d = (dz[:, None] * net.v * ((sums > 0) & (sums < 1))).reshape(-1, 2, hidden)
    d[black] = d[black, ::-1]
    by_view = x.T @ d.reshape(-1, 2 * hidden)
    return loss, Net(by_view[:, :hidden] + by_view[MIRROR, hidden:], d.sum(axis=(0, 1)),
                     dz @ active, dz.sum())


def limit(net):
    """Brings parameters back into the range of their integers."""
    most = ACTIVE * OUTPUT_UNIT
    np.clip(net.w, -1, 1, out=net.w)
    np.clip(net.v, -most, most, out=net.v)
    np.clip(net.c, -BIAS_LIMIT / SCALE, BIAS_LIMIT / SCALE, out=net.c)


def fast_gradient():
    """gradient() of gradient.c, built when it is older than its source."""
    source = Path(__file__).with_name("gradient.c")
    library = source.parents[1] / "build" / "gradient.dylib"
    if not library.exists() or library.stat().st_mtime < source.stat().st_mtime:
        library.parent.mkdir(exist_ok=True)
        subprocess.run(["cc", "-O3", "-ffast-math", "-mcpu=native", "-Wall", "-Wextra", "-shared",
                        source, "-o", library], check=True)
    function = ctypes.CDLL(str(library)).gradient
    function.restype = None
    function.argtypes = [ctypes.c_int, ctypes.c_int] + [
        np.ctypeslib.ndpointer(kind, flags="C") for kind in
        (dataset.RECORD, np.float32, np.int64, np.uint8, np.float32, np.float32)]
    return function


def flat(net):
    return np.concatenate([np.ravel(p) for p in net]).astype(np.float32)


def views(values, hidden):
    """The Net whose arrays lie in the vector values."""
    w, b, v, c = np.split(values, np.cumsum([768 * hidden, hidden, 2 * hidden]))
    return Net(w.reshape(768, hidden), b, v, c.reshape(()))


def train(records, target, hidden, epochs, batch, rate, seed, report=None):
    """target is from White's view. Half of the positions of a batch, drawn anew each
    time, are flipped left to right: apart from castling the rules stay the same, and
    a network sees twice the positions, so it learns less of single games by heart.
    report(epoch, net) is called after each epoch."""
    rng = np.random.default_rng(seed)
    gradient = fast_gradient()
    values = flat(start(hidden, rng))
    net, g = views(values, hidden), np.empty_like(values)
    records = np.ascontiguousarray(records)
    own = np.where(records["side"] == 1, 1 - target, target).astype(np.float32)
    mean, square = np.zeros_like(values), np.zeros_like(values)
    steps, step = epochs * (len(records) // batch), 0
    for epoch in range(epochs):
        order = rng.permutation(len(records))
        for first in range(0, len(records) - batch + 1, batch):
            gradient(hidden, batch, records, own, order[first:first + batch],
                     rng.integers(0, 2, batch, np.uint8), values, g)
            now = rate * (1 + np.cos(np.pi * step / steps)) / 2
            step += 1
            mean += .1 * (g - mean)
            square += .001 * (g * g - square)
            values -= now * (mean / (1 - .9 ** step)) / (np.sqrt(square / (1 - .999 ** step)) + 1e-8)
            limit(net)
        if report:
            report(epoch, net)
    return net


def predict(net, records):
    """Expected score of the side to move."""
    return np.concatenate([
        sigmoid(forward(net, inputs(part["board"]), part["side"] == 1)[2])
        for part in (records[i:i + CHUNK] for i in range(0, len(records), CHUNK))])


# ---- integers ----

def quantise(net):
    def integers(values, unit, most, kind):
        return np.clip(np.rint(values / unit), -most, most).astype(kind)

    return Weights(integers(net.w, 1 / ACTIVE, 127, np.int8),
                   integers(net.b, 1 / ACTIVE, 0x7FFF, np.int16),
                   integers(net.v, OUTPUT_UNIT, 127, np.int8).reshape(2, -1),
                   integers(net.c, 1 / SCALE, BIAS_LIMIT, np.int16))


def quarter_square(n):
    """n * n / 4 / 2^SHIFT to nearest, halves up."""
    return (n * n + (2 << SHIFT)) >> (SHIFT + 2)


def evaluate(weights, records):
    """What eval() of eval_net.c returns, computed from its description."""
    hidden, scores = len(weights.bias), []
    w = weights.weight.astype(np.float32)       # exact: all sums are far below 2^24
    v = weights.output.ravel().astype(int)
    for first in range(0, len(records), CHUNK):
        part = records[first:first + CHUNK]
        net = Net(w, weights.bias.astype(np.float32), np.zeros(2 * hidden), 0)
        a = np.clip(forward(net, inputs(part["board"]), part["side"] == 1)[0], 0, ACTIVE).astype(int)
        terms = quarter_square(a + v) - quarter_square(a - v)
        scores.append(terms.sum(axis=1) + int(weights.output_bias))
    return np.concatenate(scores)


def header(weights, comment):
    hidden = len(weights.bias)

    def rows(values):
        values = [int(v) for v in np.ravel(values)]
        return "\n".join("    " + " ".join(f"{v}," for v in values[i:i + 16])
                         for i in range(0, len(values), 16))

    lines = ["/* Generated by train/fit_net.py; do not edit.", " *"]
    lines += [f" * {line}" for line in comment]
    lines += [" *", " * eval_net.c describes the numbers. */",
              f"#define NET_SHIFT {SHIFT}",
              "/* By input: own pawn on a1, b1, ... h8, own knight, ... king, then the enemy's. */",
              f"static const int8_t WEIGHT[768][{hidden}] = {{"]
    for i, row in enumerate(weights.weight):
        if i % 64 == 0:
            owner = "enemy" if i >= 384 else "own"
            lines.append(f"    /* {owner} {'pawn knight bishop rook queen king'.split()[i // 64 % 6]} */")
        lines.append("    {" + ",".join(map(str, row)) + "},")
    lines += ["};", f"static const int16_t BIAS[{hidden}] = {{", rows(weights.bias), "};",
              f"static const int8_t OUTPUT[2][{hidden}] = {{"]
    lines += ["    {" + ",".join(map(str, row)) + "}," for row in weights.output]
    lines += ["};", f"static const int16_t OUTPUT_BIAS = {weights.output_bias};",
              "static const uint8_t PRODUCT[382] = {",
              rows(quarter_square(np.arange(-127, 255))), "};"]
    return "\n".join(lines) + "\n"


def read_comment(path):
    """The comment that header() was given."""
    lines = Path(path).read_text().split("*/")[0].split("\n")[2:-2]
    return [line[3:] for line in lines]


def read_header(path):
    """The Weights in a header that header() wrote."""
    text = re.sub(r"/\*.*?\*/", "", Path(path).read_text(), flags=re.S)
    found = {name: np.array([int(n) for n in re.findall(r"-?\d+", body)])
             for name, body in re.findall(r"u?int\d+_t (\w+)[^=]* = ([^;]*);", text)}
    hidden = len(found["BIAS"])
    return Weights(found["WEIGHT"].reshape(768, hidden), found["BIAS"],
                   found["OUTPUT"].reshape(2, hidden), found["OUTPUT_BIAS"][0])


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("data", nargs="+", type=Path)
    parser.add_argument("--hidden", type=int, choices=(8, 16), required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--note", required=True, help="seeds and engines behind the data")
    # Chosen by validation loss; RESULTS.md has the figures.
    parser.add_argument("--epochs", type=int, default=20)
    parser.add_argument("--batch", type=int, default=1024)
    parser.add_argument("--rate", type=float, default=.001)
    parser.add_argument("--seed", type=int, default=1, help="of the first weights and the order")
    parser.add_argument("--share", type=float, default=.4,
                        help="of the result in the target; the rest is the search score")
    args = parser.parse_args()

    records, validation = map(contested, dataset.split(dataset.load(args.data), SPLIT_SEED))
    parts = []
    for r in (records, validation):
        t = targets(r, SCALE, args.share).astype(np.float32)
        parts.append((r, t, np.where(r["side"] == 1, 1 - t, t)))
    print(f"{len(records)} + {len(validation)} positions; "
          f"best scale of the scores {best_scale(validation)}", flush=True)

    def report(epoch, net):
        if (epoch + 1) % 5:
            return
        loss = log_loss(predict(net, validation), parts[1][2])
        print(f"epoch {epoch + 1}: validation loss {loss:.5f}", flush=True)

    net = train(records, parts[0][1], args.hidden, args.epochs, args.batch, args.rate, args.seed,
                report)
    weights = quantise(net)
    floating = [log_loss(predict(net, r), own) for r, _, own in parts]
    integer = [log_loss(sigmoid(evaluate(weights, r) / SCALE), own) for r, _, own in parts]
    result = [f"{len(records)} training positions, loss {floating[0]:.5f}, as integers {integer[0]:.5f};",
              f"{len(validation)} validation positions, loss {floating[1]:.5f}, "
              f"as integers {integer[1]:.5f}; scale {SCALE}"]
    print("\n".join(result))
    replace_file(args.out, header(weights, [
        args.note, "Command, in core/: python3 train/fit_net.py " + shlex.join(sys.argv[1:]),
        *result]))


if __name__ == "__main__":
    main()
