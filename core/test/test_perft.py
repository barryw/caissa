"""Perft of the C model against python-chess, at every depth up to the limit.

python-chess is slow, so its counts are kept in perft_expected.json. Entries
missing from that file are computed and added.
"""
import json
import subprocess
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import chess
import pytest

CORE = Path(__file__).resolve().parents[1]
CACHE = Path(__file__).with_name("perft_expected.json")

POSITIONS = [
    (chess.STARTING_FEN, 5),
    ("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 4),
    ("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5),
    ("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 4),
    ("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 4),
    ("n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", 5),
]


def reference(board, depth):
    if depth == 1:
        return board.legal_moves.count()
    total = 0
    for move in board.legal_moves:
        board.push(move)
        total += reference(board, depth - 1)
        board.pop()
    return total


def reference_counts(position):
    fen, depth = position
    return [reference(chess.Board(fen), d) for d in range(1, depth + 1)]


@pytest.fixture(scope="module")
def expected():
    cache = json.loads(CACHE.read_text()) if CACHE.exists() else {}
    missing = [(f, d) for f, d in POSITIONS if len(cache.get(f, [])) < d]
    if missing:
        with ProcessPoolExecutor(max_workers=min(8, len(missing))) as pool:
            for (fen, _), counts in zip(missing, pool.map(reference_counts, missing)):
                cache[fen] = counts
        CACHE.write_text(json.dumps(cache, indent=1) + "\n")
    return cache


@pytest.fixture(scope="module")
def model():
    """The model with the default evaluation."""
    made = subprocess.run(["make", "-s", "-C", str(CORE), "default-model"], check=True,
                          capture_output=True, text=True)
    return CORE / made.stdout.split()[-1]


def run(model, *args):
    return subprocess.run([model, *map(str, args)], capture_output=True, text=True, timeout=60)


@pytest.mark.parametrize("fen,depth", POSITIONS)
def test_perft(model, expected, fen, depth):
    counts = []
    for d in range(1, depth + 1):
        result = run(model, "perft", fen, d)
        assert result.returncode == 0, result.stderr
        counts.append(int(result.stdout))
    assert counts == expected[fen][:depth]


@pytest.mark.parametrize("args", [
    ("nonsense",), ("perft", chess.STARTING_FEN), ("perft", "bad fen", 1),
    ("perft", chess.STARTING_FEN, "x"), ("perft", chess.STARTING_FEN, -1),
    ("perft", chess.STARTING_FEN, 33),
])
def test_bad_arguments(model, args):
    result = run(model, *args)
    assert result.returncode == 2 and result.stderr and not result.stdout
