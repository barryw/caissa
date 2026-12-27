import sys
from functools import cache
from pathlib import Path

import chess
import pytest

MATCH = Path(__file__).resolve().parents[1] / "tools/match"
OPENINGS = MATCH / "openings"
sys.path.insert(0, str(MATCH))
import make_endings  # noqa: E402
import make_openings  # noqa: E402
from make_openings import load_openings  # noqa: E402

SETS = {"openings_tune.txt": 400, "openings_final.txt": 600, "openings_selfplay.txt": 4000,
        "openings_asm.txt": 400, "openings_strength.txt": 2000, "openings_long.txt": 100,
        "openings_confirm.txt": 1000, "openings_speed.txt": 400,
        "openings_rating.txt": 820, "openings_uneven.txt": 1300,
        "openings_levels.txt": 320, "openings_tournament.txt": 240,
        "openings_delivered.txt": 400, "openings_quirkafleeg.txt": 700,
        "openings_leo.txt": 720, "openings_chessxl.txt": 800,
        "openings_chesscard.txt": 760, "openings_chessxl_reu.txt": 500}


@cache
def finals(name):
    """Final board of each opening; push fails the test on an illegal move."""
    boards = []
    for line in load_openings(OPENINGS / name):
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


def test_no_set_is_left_out_here():
    assert set(SETS) == {path.name for path in OPENINGS.glob("openings_*.txt")}


def test_the_openings_in_the_book_of_colossus():
    """common_openings.txt, of one match only: written by hand, short, and always White to move."""
    boards = finals("common_openings.txt")
    assert len(boards) == len({b.epd() for b in boards}) == 53
    assert {len(b.move_stack) for b in boards} == {2, 4} and all(b.turn for b in boards)
    # Of the other sets two hold one of its positions each, at the numbers that RESULTS.md counts by.
    places = {b.epd(): i for i, b in enumerate(boards)}
    shared = [(name, places[b.epd()], i) for name in SETS for i, b in enumerate(finals(name)) if b.epd() in places]
    assert shared == [("openings_selfplay.txt", 26, 808), ("openings_strength.txt", 32, 1048)]


def test_final_positions_are_distinct_within_and_between_sets():
    # EPD is placement, side, castling, en passant
    keys = [b.epd() for name in SETS for b in finals(name)]
    assert len(set(keys)) == len(keys)


@pytest.mark.parametrize("name", SETS)
def test_both_sides_to_move(name):
    boards = finals(name)
    white = sum(b.turn == chess.WHITE for b in boards)
    # White is to move in about 59%, as 3 of the 5 lengths are even. In 100 openings that
    # scatters by 5 points, so a small set gets three times that: no test of the generator.
    # A match plays both colours of every opening, so the share favours nobody.
    slack = 0 if len(boards) >= 400 else 0.15
    assert 0.4 - slack <= white / len(boards) <= 0.6 + slack


def test_an_existing_file_is_never_written(tmp_path, monkeypatch):
    monkeypatch.setattr(make_openings, "HERE", tmp_path)
    monkeypatch.setattr(make_openings, "STOCKFISH", "/no/such/engine")  # refused before it starts
    path = tmp_path / "openings_tune.txt"
    path.write_text("e2e4 e7e5 g1f3 b8c6\n")
    with pytest.raises(FileExistsError):
        make_openings.make("openings_tune.txt", 1)
    assert path.read_text() == "e2e4 e7e5 g1f3 b8c6\n"


def test_positions_of_every_other_set_are_left_out(tmp_path, monkeypatch):
    first = [next(make_openings.candidates(set())).epd()]
    monkeypatch.setattr(make_openings, "HERE", tmp_path)
    assert make_openings.known_positions() == set()
    board = next(make_openings.candidates(set()))
    (tmp_path / "openings_a.txt").write_text(" ".join(m.uci() for m in board.move_stack) + "\n")
    assert make_openings.known_positions() == set(first)
    assert next(make_openings.candidates(make_openings.known_positions())).epd() != first[0]


def test_another_seed_is_another_stream():
    first = [[next(source).epd() for _ in range(20)] for source in (
        make_openings.candidates(set()), make_openings.candidates(set(), make_openings.SEED),
        make_openings.candidates(set(), 1))]
    assert first[0] == first[1] and not set(first[0]) & set(first[2])


def test_endings_have_something_to_convert():
    lines = load_openings(OPENINGS / "endings_selfplay.txt")
    assert len(lines) == len(set(map(tuple, lines))) == 2000
    for line in lines[::20]:
        board = chess.Board()
        for uci in line:
            assert not make_endings.fits(board)     # it is the first in its game
            board.push_uci(uci)
        assert make_endings.fits(board)
    assert not make_endings.fits(chess.Board())
