"""Self-play records as written by `model gen`.

A record is 36 bytes: the board, the side to move, the game's result and the
search score, the last two from White's view. A record of 36 0xFF bytes ends
every game, also a game with no records.
"""
import numpy as np

RECORD = np.dtype([
    ("board", "u1", 32),    # piece codes, 4 bits per square; see unpack
    ("side", "u1"),         # 0 White to move, 1 Black
    ("result", "u1"),       # 0 White lost, 1 draw, 2 White won
    ("score", "<i2"),       # centipawns, or a mate score beyond 20000
])


def is_separator(data):
    return data["side"] == 0xFF


def load(paths):
    """All records of the files in order, separators included, as one RECORD array."""
    parts = []
    for path in paths:
        raw = np.fromfile(path, np.uint8)
        if raw.size % RECORD.itemsize:
            raise ValueError(f"{path}: size is not a multiple of {RECORD.itemsize}")
        if raw.size == 0 or not (raw[-RECORD.itemsize:] == 0xFF).all():
            raise ValueError(f"{path}: does not end in a separator")
        parts.append(raw.view(RECORD))
    return np.concatenate(parts)


def split(data, seed):
    """(train, validation) records of loaded data, without separators.

    About 10% of the games, chosen by the seed, go to validation; all records of
    a game stay together.
    """
    ends = is_separator(data)
    game = np.cumsum(ends)[~ends]       # separators before each record
    chosen = np.random.default_rng(seed).random(np.count_nonzero(ends)) < 0.1
    records, validation = data[~ends], chosen[game]
    return records[~validation], records[validation]


def contested(records):
    """Records in which both sides have more than a king. Against a bare king the
    result shows whether the engine can mate in 50 moves at its node count, not
    what the position is worth, and each game that fails adds about 80 positions
    labelled drawn."""
    board = unpack(records["board"])
    white = ((board > 0) & (board < 8)).sum(axis=1)
    black = (board > 8).sum(axis=1)
    return records[(white > 1) & (black > 1)]


def unpack(boards):
    """(N, 32) packed boards to (N, 64) piece codes, a1, b1, ... h8.

    A code is 0 for empty, else 1 to 6 for pawn, knight, bishop, rook, queen,
    king, plus 8 for Black. The low half of each byte is the first square.
    """
    return np.stack((boards & 15, boards >> 4), axis=-1).reshape(len(boards), 64)
