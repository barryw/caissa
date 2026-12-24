#!/usr/bin/env python3
"""Fit the weights of the hand evaluation to self-play data.

    fit_hand.py DATA... --out hand_weights.h --note TEXT [--ridge R] [--model BINARY]

Logistic regression: sigmoid(evaluation / scale), from White's view, is fitted to
0.7 * game result + 0.3 * sigmoid(search score / scale). The scale, in centipawns,
is the one with which the search scores of the validation games predict their
results best. Positions with a bare king are left out; see contested(). What the
features are is known to C only: `model features` lists the groups and extracts the
counts.
"""
import argparse
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dataset  # noqa: E402

CORE = Path(__file__).resolve().parents[1]
MODEL = CORE / "build" / "hand" / "model"
PHASE_MAX = 16
RESULT_SHARE = 0.7
MATE = 20000            # scores from here on are mates
SPLIT_SEED = 1
CHUNK = 8192            # positions made dense at a time


def feature_groups(model):
    """[(name, size)] in feature order."""
    text = subprocess.run([model, "features"], check=True, capture_output=True, text=True).stdout
    return [(name, int(size)) for name, size in map(str.split, text.splitlines())]


class Features:
    """What `model features` wrote: the feature counts of each position."""

    def __init__(self, path):
        cells = np.fromfile(path, "<u2").reshape(-1, 2)
        self.index, self.count = cells[:, 0], cells[:, 1].astype(np.int16)
        self.start = np.append(np.flatnonzero(self.index == 0xFFFF), len(cells))
        self.phase = self.count[self.start[:-1]].astype(np.float32) / PHASE_MAX
        assert (self.index[self.start[:-1] + 1] == 0xFFFE).all()
        self.eval = self.count[self.start[:-1] + 1]       # White's view

    def __len__(self):
        return len(self.phase)

    def dense(self, first, last, size):
        """Rows first to last - 1: middlegame columns, then endgame columns."""
        start = self.start[first:last + 1]
        cells = slice(start[0], start[-1])
        row = np.repeat(np.arange(last - first), np.diff(start))
        index = self.index[cells]
        real = index < 0xFFFE
        counts = np.zeros((last - first, size), np.float32)
        counts[row[real], index[real]] = self.count[cells][real]
        phase = self.phase[first:last, None]
        return np.hstack((counts * phase, counts * (1 - phase)))


def extract(model, records):
    with tempfile.TemporaryDirectory(dir=CORE / "build") as folder:
        source, target = Path(folder, "records"), Path(folder, "features")
        records.tofile(source)
        subprocess.run([model, "features", source, target], check=True)
        features = Features(target)
    assert len(features) == len(records)
    return features


def sigmoid(x):
    return 1 / (1 + np.exp(-np.clip(x, -50, 50)))


def log_loss(probability, target):
    """Mean over all positions; soft targets have a floor above 0."""
    # 32 bits would round the upper bound to 1, whose loss is infinite.
    p = np.clip(probability.astype(float), 1e-9, 1 - 1e-9)
    return float(-np.mean(target * np.log(p) + (1 - target) * np.log(1 - p)))


def contested(records):
    """Records in which both sides have more than a king. Against a bare king the
    result shows whether the engine can mate in 50 moves at its node count, not
    what the position is worth, and each game that fails adds about 80 positions
    labelled drawn."""
    board = dataset.unpack(records["board"])
    white = ((board > 0) & (board < 8)).sum(axis=1)
    black = (board > 8).sum(axis=1)
    return records[(white > 1) & (black > 1)]


def best_scale(records):
    """The scale at which search scores predict results best."""
    plain = np.abs(records["score"].astype(int)) < MATE
    score, result = records["score"][plain].astype(float), records["result"][plain] / 2
    scales = np.arange(50, 1001, 5)
    losses = [log_loss(sigmoid(score / s), result) for s in scales]
    best = int(np.argmin(losses))
    if best in (0, len(scales) - 1):
        raise ValueError("no scale from 50 to 1000 fits the search scores")
    return int(scales[best])


def targets(records, scale, share=RESULT_SHARE):
    return (share * records["result"] / 2
            + (1 - share) * sigmoid(records["score"] / scale))


def penalty(groups, ridge):
    """Quadratic form that pulls every weight to 0, but piece-square weights to
    their piece's mean, which is its material value and stays free."""
    size = sum(n for _, n in groups)
    matrix, first = np.eye(2 * size), 0
    for name, n in groups:
        if name.endswith("_square") and name != "king_square":
            for block in (first, size + first):
                matrix[block:block + n, block:block + n] -= 1 / n
        first += n
    return ridge * matrix


def fit(features, target, matrix, rounds=30):
    """Newton's method; weights in units of the scale."""
    size = len(matrix) // 2
    weights = np.zeros(2 * size)
    for _ in range(rounds):
        gradient, curvature = matrix @ weights, matrix.copy()
        for first in range(0, len(features), CHUNK):
            last = min(first + CHUNK, len(features))
            x = features.dense(first, last, size)
            p = sigmoid(x @ weights.astype(np.float32))
            gradient += x.T @ (p - target[first:last]).astype(np.float32)
            root = x * np.sqrt(p * (1 - p)).astype(np.float32)[:, None]
            curvature += root.T @ root
        # Features the data never shows have no curvature but the penalty's.
        step = np.linalg.solve(curvature + 1e-6 * np.eye(2 * size), gradient)
        weights -= step
        print(f"largest step {np.abs(step).max():.2g}", file=sys.stderr, flush=True)
        if np.abs(step).max() < 1e-4:
            return weights
    raise RuntimeError("the fit did not converge")


def score(features, weights):
    """Evaluations from White's view; weights of shape (features, 2)."""
    flat = weights.T.ravel().astype(np.float32)
    return np.concatenate([features.dense(i, min(i + CHUNK, len(features)), len(weights)) @ flat
                           for i in range(0, len(features), CHUNK)])


def header(weights, groups, comment):
    lines = ["/* Generated by train/fit_hand.py; do not edit.", " *"]
    lines += [f" * {line}" for line in comment]
    lines += [" *", " * Middlegame and endgame weight of every feature of eval_hand.h, in centipawns. */",
              f"static const int16_t WEIGHT[{len(weights)}][2] = {{"]
    first = 0
    for name, n in groups:
        lines.append(f"    /* {name} */")
        for i in range(first, first + n, 8):
            lines.append("    " + " ".join(f"{{{mg},{eg}}},"
                                           for mg, eg in weights[i:min(i + 8, first + n)]))
        first += n
    return "\n".join(lines) + "\n};\n"


def replace_file(path, text):
    """Writes the file whole or not at all."""
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(text)
    os.replace(temporary, path)


def describe(weights, groups):
    """The weights in short, piece-square ones as mean, least and greatest."""
    first = 0
    for name, n in groups:
        part = weights[first:first + n]
        first += n
        for side, w in zip(("mg", "eg"), part.T):
            text = f"mean {w.mean():.0f}, {w.min()} to {w.max()}" if n == 64 else " ".join(map(str, w))
            print(f"  {name:16} {side} {text}")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("data", nargs="+", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--note", required=True, help="round, seeds and engine behind the data")
    parser.add_argument("--ridge", type=float, default=100.0,
                        help="pull of rare weights to 0 (default %(default)s; round 1 validation "
                             "loss was .48711, .48709, .48708 and .48725 at 1, 10, 100 and 1000)")
    parser.add_argument("--model", type=Path, default=MODEL)
    args = parser.parse_args()

    groups = feature_groups(args.model)
    train, validation = map(contested, dataset.split(dataset.load(args.data), SPLIT_SEED))
    scale = best_scale(validation)
    parts = [(extract(args.model, r), targets(r, scale)) for r in (train, validation)]
    free = fit(*parts[0], penalty(groups, args.ridge)) * scale
    weights = np.rint(free.reshape(2, -1).T).astype(int)
    if np.abs(weights).max() > 0x7FFF:
        raise ValueError("a weight does not fit 16 bits")

    losses = [log_loss(sigmoid(score(f, weights) / scale), t) for f, t in parts]
    result = (f"{len(train)} training positions, loss {losses[0]:.5f}; "
              f"{len(validation)} validation positions, loss {losses[1]:.5f}; scale {scale}")
    print(result)
    describe(weights, groups)
    replace_file(args.out, header(weights, groups, [
        args.note, "Command, in core/: python3 train/fit_hand.py " + shlex.join(sys.argv[1:]), result]))


if __name__ == "__main__":
    main()
