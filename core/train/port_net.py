#!/usr/bin/env python3
"""Fit a network of 8 units to what the 6502 core takes for granted.

    port_net.py NET.h GAMES.bin OUT.h

- The units are put in the order with the fewest changes of a sum's high byte, which cost
  cycles, counted between successive positions of GAMES. The score stays the same.
- Outputs of nearly the same size are made equal until the tables of products fit.
- Weights of a pawn on the 7th rank, or of what it becomes, are moved until no promotion has
  more overflows than the log of an update has room for.
- Among orders as good, the first with which the core links is taken: where eval.s needs code
  for overflows depends on the units, and with some its branches are too long.

The losses in the header are those before these changes; a line there says how large they were.
"""
import itertools
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dataset  # noqa: E402
import fit_net  # noqa: E402

CORE = Path(__file__).resolve().parents[1]
CENTRE_OF = (88, 104, 0, 0, 0, 0, 104, 104)     # as in gen_tables.c
TABLE_BYTES = 8192 - 8000 + 4 * 256 + 6 * 128   # what the present net leaves for products
MOST_OVERFLOWS = 11                             # check_overflows
PAWN = 0
ONE_VIEW = ((0, 0),)
EITHER_VIEW = ((0, 0), (0, 7), (7, 0), (7, 7))  # of a curve net: who sees the files exchanged


def high_byte_changes(weights, data):
    """{centre: how often a unit's high byte changes from one record to the next}."""
    real = ~dataset.is_separator(data)
    w = weights.weight.astype(np.float32)
    sums = np.zeros((len(data), 2, 8), int)
    sums[real] = (fit_net.inputs(data["board"][real])
                  @ np.hstack((w, w[fit_net.MIRROR]))).reshape(-1, 2, 8)
    sums += weights.bias
    same_game = real[1:] & real[:-1]
    return {centre: (np.diff((sums - centre + 128) // 256, axis=0) != 0)[same_game].mean((0, 1))
            for centre in set(CENTRE_OF)}


def table_bytes(output):
    """Of the tables gen_tables.c makes, one for all outputs with the same size and centre."""
    kinds = {(abs(int(v)), centre) for side in output for v, centre in zip(side, CENTRE_OF)}
    return sum(256 if centre else 128 for _, centre in kinds)


def snap(output):
    """Merges the closest sizes of outputs with one centre until the tables fit."""
    output = output.astype(int)
    while table_bytes(output) > TABLE_BYTES:
        gaps = []
        for centre in set(CENTRE_OF):
            sizes = np.unique(np.abs(output[:, np.array(CENTRE_OF) == centre]))
            gaps += [((b - a) / (2 if centre else 1), centre, a, b)
                     for a, b in zip(sizes, sizes[1:])]
        _, centre, a, b = min(gaps)
        here = (np.array(CENTRE_OF) == centre) & ((np.abs(output) == a) | (np.abs(output) == b))
        # 127 stays: it is where most outputs are.
        output[here] = np.sign(output[here]) * (b if b == 127 else round((a + b) / 2))
    return output.astype(np.int8)


def orders(weights, data):
    """All sensible orders of the units, the cheapest first."""
    changes, found = high_byte_changes(weights, data), []
    for first in range(8):
        others = [u for u in range(8) if u != first]
        for near in itertools.combinations(others, 3):
            rest = [u for u in others if u not in near]
            order = [first, near[0], *rest, near[1], near[2]]
            cost = sum(changes[c][u] for c, u in zip(CENTRE_OF, order))
            output = weights.output[:, order].astype(int)
            # A changed high byte costs about 120 cycles; an output moved by 1 may cost strength.
            cost += .001 * np.abs(snap(output) - output).sum()
            found.append((cost, first, near, rest))
    for _, first, near, rest in sorted(found):
        for a in itertools.permutations(near):
            for b in itertools.permutations(rest):
                yield [first, a[0], *b, a[1], a[2]]


def links(weights):
    """Does the 6502 core build with them?"""
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, "net8_weights.h").write_text(fit_net.header(weights, []))
        made = subprocess.run(["make", "-s", "-C", CORE, "core-image", f"IMAGE={folder}",
                               f"CFLAGS=-O2 -I{folder}"], capture_output=True, text=True)
    if made.returncode and "out of range" not in made.stderr:
        raise RuntimeError(made.stderr)
    return made.returncode == 0


def arrange(weights, data):
    """The units in the cheapest order that links, their outputs snapped; and the order."""
    for order in orders(weights, data):
        arranged = fit_net.Weights(weights.weight[:, order], weights.bias[order],
                                   snap(weights.output[:, order]), weights.output_bias)
        if links(arranged):
            return arranged, order


def cells(owner, kind, square, view):
    """The 16 weights of a row of gen_tables.c: (inputs, units)."""
    inputs = np.repeat([owner * 384 + kind * 64 + (square ^ view[0]),
                        (1 - owner) * 384 + kind * 64 + (square ^ 56 ^ view[1])], 8)
    return inputs, np.tile(np.arange(8), 2)


def promotions():
    for kind in range(1, 5):
        for start in range(48, 56):
            for to in range(max(start + 7, 56), min(start + 10, 64)):
                for taken in range(1, 5):
                    yield kind, start, to, taken


def as_byte(n):
    return (n + 128) % 256 - 128


def overflows(change, gone):
    """By unit: 0 to 2, in the two steps of an update with a capture."""
    rest = as_byte(change) - gone
    return (change != as_byte(change)).astype(int) + (rest != as_byte(rest))


def repair(weights, views=ONE_VIEW):
    """Returns the weights with no more than MOST_OVERFLOWS in a promotion, and how many units of
    weight that moved. Each step makes the smallest move that saves the worst promotion one."""
    w, moved = weights.weight.astype(int), 0
    shifts = np.array(sorted(range(-254, 255), key=abs))
    while True:
        worst = MOST_OVERFLOWS
        for (kind, start, to, taken), view in itertools.product(promotions(), views):
            new, old, gone = (cells(0, kind, to, view), cells(0, PAWN, start, view),
                              cells(1, taken, to, view))
            count = overflows(w[new] - w[old], w[gone])
            if count.sum() > worst:
                worst, found = count.sum(), (new, old, w[new] - w[old], w[gone], count)
        if worst == MOST_OVERFLOWS:
            return weights._replace(weight=w.astype(np.int8)), moved
        new, old, change, gone, count = found
        fewer = np.array([overflows(change + shift, gone) < count for shift in shifts])
        i = np.argmin(np.where(fewer.any(0), fewer.argmax(0), len(shifts)))
        shift = shifts[fewer[:, i].argmax()]
        # Half on each weight, or more on one where the other has no room.
        a, b = w[new[0][i], new[1][i]], w[old[0][i], old[1][i]]
        moved_a = np.clip(a + shift - int(shift / 2), -127, 127)
        moved_b = np.clip(moved_a - (a - b + shift), -127, 127)
        moved_a = a - b + shift + moved_b
        w[new[0][i], new[1][i]], w[old[0][i], old[1][i]] = moved_a, moved_b
        if abs(moved_a) > 127:
            raise ValueError("a weight would leave its range")
        moved += abs(int(shift))


def main():
    source, games, out = sys.argv[1:]
    weights = fit_net.read_header(source)
    before = weights.output
    weights, moved = repair(weights)
    weights, order = arrange(weights, dataset.load([games])[:40000])
    outputs = np.abs(weights.output.astype(int) - before[:, order]).sum()
    note = (f"Then train/port_net.py: units {order}, outputs moved by {outputs} in all, "
            f"weights by {moved}.")
    comment = fit_net.read_comment(source) + [note]
    fit_net.replace_file(Path(out), fit_net.header(weights, comment))
    print(note)


if __name__ == "__main__":
    main()
