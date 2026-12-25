"""Fits a trained network with response curves to what the 6502 core takes for granted.

Weights of a pawn on the 7th rank, or of what it becomes, are moved until no promotion has more
overflows than the log of an update has room for, however the two sides see the files. All else that
the core cannot take is refused by 6502/gen_tables.c: train with another seed then.
"""
import itertools

import numpy as np

MOST_OVERFLOWS = 11                             # check_overflows in gen_tables.c
PAWN = 0
VIEWS = ((0, 0), (0, 7), (7, 0), (7, 7))        # which side sees the files exchanged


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


def repair(weights):
    """Returns the weights with no more than MOST_OVERFLOWS in a promotion, and how many units of
    weight that moved. Each step makes the smallest move that saves the worst promotion one."""
    w, moved = weights.weight.astype(int), 0
    shifts = np.array(sorted(range(-254, 255), key=abs))
    while True:
        worst = MOST_OVERFLOWS
        for (kind, start, to, taken), view in itertools.product(promotions(), VIEWS):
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
