import sys
from functools import cache
from pathlib import Path

import chess
import pytest

MATCH = Path(__file__).resolve().parents[1] / "match"
sys.path.insert(0, str(MATCH))
from make_openings import load_openings  # noqa: E402

SETS = {"openings_tune.txt": 400, "openings_final.txt": 600}


@cache
def finals(name):
    """Final board of each opening; push fails the test on an illegal move."""
    boards = []
    for line in load_openings(MATCH / name):
        board = chess.Board()
        for uci in line:
            move = chess.Move.from_uci(uci)
            assert move in board.legal_moves, f"{uci} in {line}"
            board.push(move)
        boards.append(board)
    return boards


@pytest.mark.parametrize("name,count", SETS.items())
def test_count_and_length(name, count):
    boards = finals(name)
    assert len(boards) == count
    assert all(4 <= len(b.move_stack) <= 8 for b in boards)


@pytest.mark.parametrize("name", SETS)
def test_game_still_open(name):
    assert not any(b.is_check() or b.is_game_over() for b in finals(name))


def test_final_positions_are_distinct_within_and_between_sets():
    # EPD is placement, side, castling, en passant
    keys = [b.epd() for name in SETS for b in finals(name)]
    assert len(set(keys)) == len(keys)


@pytest.mark.parametrize("name", SETS)
def test_both_sides_to_move(name):
    boards = finals(name)
    white = sum(b.turn == chess.WHITE for b in boards)
    assert 0.4 <= white / len(boards) <= 0.6
