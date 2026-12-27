#!/usr/bin/env python3
"""Train the network of model/eval_curve.c on self-play data.

    fit_curve.py DATA... --out curve_weights.h --note TEXT

The target mixes the game's result and sigmoid(search score / 225), from the view of the side to
move; positions with a bare king are left out. The rate of Adam falls to 0 along half a cosine. The
response of each unit is free: values at knots 16 apart with straight lines between them, the same
for both sides with opposite signs.

A side sees the board with its files exchanged if its king is on a to d. The engine decides that at
the root only, so a king that is near the middle now is sometimes seen the wrong way
round in training too, the likelier the nearer.

Changes of the high byte of a sum cost time on the 6502, so sums outside -128 to 127, where nothing
is learnt from them anyway, are pulled back by a small penalty.

Two seeds with the same loss can differ by 30 Elo: train several, and let games choose.
"""
import argparse
import ctypes
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dataset  # noqa: E402
import port_net  # noqa: E402

SCALE = 225
ONE = 127                               # the integer of a sum of 1
KNOTS = 17
MOST = 127 / SCALE                      # of a response: a table then spans at most 254
WRONG_WAY = np.array([4, 6, 16, 40, 40, 16, 6, 4]) / 128    # by the king's file
CHUNK = 65536
SPLIT_SEED = 1


class Net(NamedTuple):
    """Floating point; curve.c says what the numbers are."""
    w: np.ndarray       # (768, 8)
    b: np.ndarray       # (8,)
    f: np.ndarray       # (8, KNOTS)
    c: np.ndarray       # ()


class Weights(NamedTuple):
    """The integers of the header, by the names they have there."""
    weight: np.ndarray
    bias: np.ndarray
    sign: np.ndarray
    whole: np.ndarray
    half: np.ndarray
    output_bias: np.ndarray


def sigmoid(x):
    return 1 / (1 + np.exp(-np.clip(x, -50, 50)))


def log_loss(probability, target):
    """Mean over all positions; soft targets have a floor above 0."""
    # 32 bits would round the upper bound to 1, whose loss is infinite.
    p = np.clip(probability.astype(float), 1e-9, 1 - 1e-9)
    return float(-np.mean(target * np.log(p) + (1 - target) * np.log(1 - p)))


def views(values):
    """The Net whose arrays lie in the vector values."""
    w, b, f, c = np.split(values, np.cumsum([768 * 8, 8, 8 * KNOTS]))
    return Net(w.reshape(768, 8), b, f.reshape(8, KNOTS), c.reshape(()))


def start(rng):
    """Units begin with straight lines from 0 to 1, up and down in turn."""
    at = (16 * np.arange(KNOTS) - 128 * (np.arange(8)[:, None] < 4)) / ONE
    f = np.clip(at, 0, 1) * (rng.uniform(.3, 1, 8) * MOST * np.tile([-1, 1], 4))[:, None]
    return np.concatenate([rng.normal(0, .05, 768 * 8), np.full(8, .5), f.ravel(), [0]]
                          ).astype(np.float32)


def limit(values):
    """Brings parameters back to what the integers can hold: weights in a byte, and for half a table a
    response that stays on the side of its first value where its last one is."""
    net = views(values)
    np.clip(net.w, -1, 1, out=net.w)
    np.clip(net.f, -MOST, MOST, out=net.f)
    for f in net.f[4:, :9]:
        (np.maximum if f[-1] >= f[0] else np.minimum)(f, f[0], out=f)


def fast_gradient():
    """gradient() of curve.c, built when it is older than its source."""
    source = Path(__file__).with_name("curve.c")
    library = source.parents[2] / "build" / "curve.dylib"
    if not library.exists() or library.stat().st_mtime < source.stat().st_mtime:
        library.parent.mkdir(exist_ok=True)
        subprocess.run(["cc", "-O3", "-ffp-contract=off", "-march=native", "-Wall", "-Wextra", "-shared", "-fPIC",
                        source, "-o", library, "-lm"], check=True)
    function = ctypes.CDLL(str(library)).gradient
    function.restype = ctypes.c_double
    array = [np.ctypeslib.ndpointer(kind, flags="C") for kind in
             (dataset.RECORD, np.float32, np.int64, np.uint8, np.uint8, np.float32, np.float32)]
    function.argtypes = [ctypes.c_int, *array[:5], ctypes.c_float, *array[5:]]
    return function


def king_files(records):
    """(N, 2) files of White's and Black's king."""
    board = dataset.unpack(records["board"])
    return np.stack([(board == king).argmax(axis=1) & 7 for king in (6, 14)], axis=1).astype(np.uint8)


def own_target(records, share):
    target = (share * records["result"] / 2
              + (1 - share) * sigmoid(records["score"] / SCALE)).astype(np.float32)
    return np.where(records["side"] == 1, 1 - target, target).astype(np.float32)


def train(records, own, epochs, batch, rate, seed, penalty, report=None):
    """own is the target from the view of the side to move. Half of the positions
    of a batch are flipped left to right. report(epoch, values) follows each epoch."""
    rng, gradient = np.random.default_rng(seed), fast_gradient()
    values = start(rng)
    g = np.empty_like(values)
    mean, square = np.zeros_like(values), np.zeros_like(values)
    records, files = np.ascontiguousarray(records), king_files(records)
    steps, step = epochs * (len(records) // batch), 0
    for epoch in range(epochs):
        order = rng.permutation(len(records))
        for first in range(0, len(records) - batch + 1, batch):
            chosen, flip = order[first:first + batch], rng.integers(0, 2, batch, np.uint8)
            now_files = files[chosen] ^ (7 * flip)[:, None]
            seen = (now_files < 4) ^ (rng.random((batch, 2)) < WRONG_WAY[now_files])
            view = (seen[:, 0] + 2 * seen[:, 1]).astype(np.uint8)
            gradient(batch, records, own, chosen, flip, view, penalty, values, g)
            now = rate * (1 + np.cos(np.pi * step / steps)) / 2
            step += 1
            mean += .1 * (g - mean)
            square += .001 * (g * g - square)
            values -= now * (mean / (1 - .9 ** step)) / (np.sqrt(square / (1 - .999 ** step)) + 1e-8)
            limit(values)
        if report:
            report(epoch, values)
    return values


def loss(values, records, own):
    """Mean log loss, each side seeing the board as its king stands."""
    view = (king_files(records) < 4) @ np.array([1, 2], np.uint8)
    return fast_gradient()(len(records), np.ascontiguousarray(records), own, np.arange(len(records)),
                           np.zeros(len(records), np.uint8), view.astype(np.uint8), 0, values,
                           np.empty_like(values))


# ---- integers ----

def quantise(values):
    """The Weights. A constant in a response cancels between the sides, so a whole table begins at
    its least value and half a table at 0, where it stays on one side of 0."""
    net = views(values.astype(float))
    whole = np.stack([np.interp(np.arange(-128, 128), 16 * np.arange(KNOTS) - 128, f)
                      for f in net.f[:4]]) * SCALE
    whole = np.rint(whole - whole.min(axis=1, keepdims=True))
    half = np.stack([np.interp(np.arange(128), 16 * np.arange(KNOTS), f) - f[0]
                     for f in net.f[4:]]) * SCALE
    sign = np.where(half[:, -1] < 0, -1, 1)
    half = np.rint(np.maximum(half * sign[:, None], 0))
    assert max(whole.max(), half.max()) <= 255
    return Weights(np.rint(net.w * ONE).astype(np.int8), np.rint(net.b * ONE).astype(np.int16),
                   np.append([1, 1, 1, 1], sign).astype(np.int8),
                   np.roll(whole, 128, axis=1).astype(np.uint8),        # by the sum's low byte
                   half.astype(np.uint8), np.int16(np.rint(net.c * SCALE)))


def evaluate(weights, records):
    """What eval() of eval_curve.c returns for positions set up anew, from its description."""
    scores = []
    for first in range(0, len(records), CHUNK):
        part = records[first:first + CHUNK]
        board, files = dataset.unpack(part["board"]).astype(int), king_files(part)
        score = np.full(len(part), int(weights.output_bias))
        for side in (0, 1):
            sums = np.tile(weights.bias.astype(int), (len(part), 1))
            files_seen = np.where(files[:, side] < 4, 7, 0)
            for square in range(64):
                code = board[:, square]
                here = np.flatnonzero(code)
                kind = (code[here] & 7) - 1 + 6 * (code[here] >> 3 != side)
                sums[here] += weights.weight[kind * 64 + (square ^ 56 * side ^ files_seen[here])]
            sign = np.where(part["side"] == side, 1, -1)
            for unit in range(8):
                if unit < 4:
                    y = weights.whole[unit][np.clip(sums[:, unit], -128, 127) & 0xFF]
                else:
                    y = weights.half[unit - 4][np.clip(sums[:, unit], 0, 127)]
                score += sign * int(weights.sign[unit]) * y.astype(int)
        scores.append(score)
    return np.concatenate(scores)


def header(weights, comment):
    def rows(array):
        return "".join("    {" + ", ".join(map(str, row)) + "},\n" for row in array.tolist())

    def row(array):
        return "{ " + ", ".join(map(str, array.tolist())) + " }"

    return "\n".join([
        "/* Generated by tools/train/fit_curve.py; do not edit.", " *", *(f" * {line}" for line in comment),
        " *", " * eval_curve.c describes the numbers. */",
        "/* By input: own pawn on a1, b1, ... h8, own knight, ... king, then the enemy's. */",
        f"static const int8_t WEIGHT[768][8] = {{\n{rows(weights.weight)}}};",
        f"static const int16_t BIAS[8] = {row(weights.bias)};",
        f"static const int8_t SIGN[8] = {row(weights.sign)};",
        "/* By the low byte of the sum: 0 to 127, then -128 to -1. */",
        f"static const uint8_t WHOLE[4][256] = {{\n{rows(weights.whole)}}};",
        f"static const uint8_t HALF[4][128] = {{\n{rows(weights.half)}}};",
        f"static const int16_t OUTPUT_BIAS = {weights.output_bias};"]) + "\n"


def read_header(path):
    """The Weights in a header that header() wrote."""
    text = re.sub(r"/\*.*?\*/", "", Path(path).read_text(), flags=re.S)
    found = {name: np.array([int(n) for n in re.findall(r"-?\d+", body)])
             for name, body in re.findall(r"u?int\d+_t (\w+)[^=]* = ([^;]*);", text)}
    return Weights(found["WEIGHT"].reshape(768, 8).astype(np.int8), found["BIAS"].astype(np.int16),
                   found["SIGN"].astype(np.int8), found["WHOLE"].reshape(4, 256).astype(np.uint8),
                   found["HALF"].reshape(4, 128).astype(np.uint8), np.int16(found["OUTPUT_BIAS"][0]))


def replace_file(path, text):
    """Writes the file whole or not at all."""
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(text)
    os.replace(temporary, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("data", nargs="+", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--note", required=True, help="seeds and engines behind the data")
    parser.add_argument("--epochs", type=int, default=40)
    parser.add_argument("--batch", type=int, default=1024)
    parser.add_argument("--rate", type=float, default=.001)
    parser.add_argument("--seed", type=int, default=1, help="of the first weights and the order")
    parser.add_argument("--share", type=float, default=.4,
                        help="of the result in the target; the rest is the search score")
    parser.add_argument("--penalty", type=float, default=3e-4, help="on sums outside -128 to 127")
    args = parser.parse_args()

    parts = [(r, own_target(r, args.share)) for r in
             map(dataset.contested, dataset.split(dataset.load(args.data), SPLIT_SEED))]
    print(f"{len(parts[0][0])} + {len(parts[1][0])} positions", flush=True)

    def report(epoch, values):
        if (epoch + 1) % 5 == 0:
            print(f"epoch {epoch + 1}: validation loss {loss(values, *parts[1]):.5f}", flush=True)

    values = train(*parts[0], args.epochs, args.batch, args.rate, args.seed, args.penalty, report)
    weights, moved = port_net.repair(quantise(values))
    integer = log_loss(sigmoid(evaluate(weights, parts[1][0]) / SCALE), parts[1][1])
    result = (f"{len(parts[0][0])} training positions; {len(parts[1][0])} validation positions, "
              f"loss {loss(values, *parts[1]):.5f}, as integers {integer:.5f}; scale {SCALE}; "
              f"weights moved by {moved} for the 6502")
    print(result)
    replace_file(args.out, header(weights, [
        args.note, "Command: python3 tools/train/fit_curve.py " + shlex.join(sys.argv[1:]),
        result]))


if __name__ == "__main__":
    main()
