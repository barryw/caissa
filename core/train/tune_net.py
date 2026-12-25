#!/usr/bin/env python3
"""Tune a trained network of 8 units, with or without response curves, by games against itself.

    tune_net.py NET.h --games 400000 --nodes 1000 --out OUT.h

Training minimises an error; this climbs in what counts, the score of games, along the few
directions games can tell apart: for each piece of each owner what it adds to each unit on any
square, and the bias of the output. Simultaneous perturbation: every pair of games is between
the weights moved by a random sign times the step of each parameter, and by the opposite; the
winner's side is moved to. train/duel.c plays them.
"""
import argparse
import shlex
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Lock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fit_curve  # noqa: E402
import fit_net  # noqa: E402
import port_net  # noqa: E402

CORE = Path(__file__).resolve().parents[1]
WORKERS = 8
# Steps by kind, pawn to king, in units of the integer weights: the more pieces, the smaller.
STEP = np.array([1.5, 3, 3, 3, 5, 6])
BIAS_STEP = 6
RATE = .002         # of a step, for a game won; falls to a tenth


def build(curve=False):
    program = CORE / "build" / ("duel_curve" if curve else "duel")
    program.parent.mkdir(exist_ok=True)
    subprocess.run(["cc", "-O3", "-mcpu=native", "-std=c99", "-Wall", "-Wextra", "-Imodel", "-Ibuild",
                    "-Itrain", *(['-DEVAL_HEADER="eval_curve.h"', "-DCURVE"] if curve else
                                  ['-DEVAL_HEADER="eval_net.h"', "-DNET_HIDDEN=8"]),
                    "train/duel.c", "model/position.c", "model/moves.c", "-o", program], cwd=CORE, check=True)
    return program


def packed(weights):
    """The bytes of duel.c's Weights, which has the fields in the same order."""
    kinds = {"bias": "<i2", "output_bias": "<i2", "whole": "u1", "half": "u1"}
    return b"".join(np.asarray(part).astype(kinds.get(name, "i1")).tobytes()
                    for name, part in weights._asdict().items())


class Duel:
    """One running duel program."""

    def __init__(self, program):
        self.process = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def play(self, seed, pairs, nodes, first, second):
        """(won, drawn, lost) by the first of two Weights."""
        self.process.stdin.write(struct.pack("<QII", seed, pairs, nodes) + packed(first)
                                 + packed(second))
        self.process.stdin.flush()
        return struct.unpack("<III", self.process.stdout.read(12))

    def close(self):
        self.process.stdin.close()
        assert self.process.wait() == 0


def steps():
    """The size of a move of each parameter: (2 owners * 6 kinds, 8 units), then the output bias.
    That of the enemy's king is left out: it is always there, as the own one is."""
    size = np.repeat(np.tile(STEP, 2)[:, None], 8, axis=1)
    size[11] = 0
    return np.append(size.ravel(), BIAS_STEP)


def moved(weights, change):
    """weights with a change of the parameters, rounded and kept in range."""
    by_square = np.repeat(change[:-1].reshape(12, 8), 64, axis=0)
    return weights._replace(
        weight=np.clip(np.rint(weights.weight + by_square), -127, 127).astype(np.int8),
        output_bias=np.int16(np.rint(weights.output_bias + change[-1])))


def tune(weights, games, nodes, seed, report):
    size, program, lock = steps(), build(isinstance(weights, fit_curve.Weights)), Lock()
    change, total, done = np.zeros_like(size), np.zeros_like(size), 0
    rng = np.random.default_rng(seed)

    def work(number):
        nonlocal change, total, done
        duel = Duel(program)
        while True:
            with lock:
                if done >= games:
                    break
                sign = rng.choice((-1., 1.), len(size))
                first, second = (moved(weights, change + s * size * sign) for s in (1, -1))
                game_seed = int(rng.integers(1 << 62))
            won, _, lost = duel.play(game_seed, 1, nodes, first, second)
            with lock:
                # Falls to a tenth, so that the last changes are small.
                rate = RATE * (1 - .9 * done / games)
                change = change + rate * (won - lost) * size * sign
                done += 2
                if done > games / 2:
                    total = total + change
                if done % 20000 == 0:
                    report(done, change / np.where(size, size, 1))
        duel.close()

    with ThreadPoolExecutor(WORKERS) as pool:
        list(pool.map(work, range(WORKERS)))
    return moved(weights, total / ((games - games // 2) // 2))


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("net", type=Path)
    parser.add_argument("--games", type=int, default=400000)
    parser.add_argument("--nodes", type=int, default=1000)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    def report(done, change):
        print(f"{done} games: change in steps, root mean square {np.sqrt(np.mean(change ** 2)):.2f}, "
              f"most {np.abs(change).max():.2f}, output bias {change[-1]:+.2f}", flush=True)

    fit = fit_curve if "WHOLE" in args.net.read_text() else fit_net
    weights = tune(fit.read_header(args.net), args.games, args.nodes, args.seed, report)
    if fit is fit_curve:        # port_net.py does it for the others
        weights, _ = port_net.repair(weights, port_net.EITHER_VIEW)
    comment = fit.read_comment(args.net) + [
        "Then, in core/: python3 train/tune_net.py " + shlex.join(sys.argv[1:])]
    fit_net.replace_file(args.out, fit.header(weights, comment))


if __name__ == "__main__":
    main()
