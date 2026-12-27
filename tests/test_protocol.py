"""The line protocol of the C model, as the match runner uses it."""
import random
import re
import subprocess

import chess
import pytest

from test_match import engines
from test_perft import model  # noqa: F401


def talk(model, *lines):  # noqa: F811
    return subprocess.run([model], input="".join(line + "\n" for line in lines),
                          capture_output=True, text=True, timeout=60)


def replies(result):
    assert result.returncode == 0 and not result.stderr, result.stderr
    return [line.split() for line in result.stdout.splitlines()]


def test_go_answers_one_line(model):  # noqa: F811
    first, deep, black = replies(talk(
        model, "new", "position startpos", "go nodes 500", "go nodes 0 depth 2",
        "position startpos moves e2e4", "go nodes 500 depth 1", "quit"))
    for reply, moves in ((first, []), (deep, []), (black, ["e2e4"])):
        assert reply[0::2] == ["move", "score", "nodes", "depth"]
        board = chess.Board()
        for uci in moves:
            board.push_uci(uci)
        assert chess.Move.from_uci(reply[1]) in board.legal_moves
    assert first[5] == "500" and deep[7] == "2" and black[7] == "1"


def test_end_of_input_is_a_quiet_end(model):  # noqa: F811
    assert replies(talk(model)) == []


def test_options_reach_the_search(model):  # noqa: F811
    on, off = replies(talk(model, "go nodes 0 depth 4", "new", "option see_prune 0",
                           "go nodes 0 depth 4"))
    assert on[5] != off[5]


def test_new_starts_over(model):  # noqa: F811
    game = ("position startpos moves e2e4 e7e5", "go nodes 1750")
    one, again = replies(talk(model, "new", *game, "new", *game))
    assert one == again
    start, _, new = replies(talk(model, "go nodes 9", *game, "new", "go nodes 9"))
    assert start == new                         # and it goes back to the first position


def test_hash_knows_the_position_not_the_way_to_it(model):  # noqa: F811
    lines = ["g1f3 g8f6 b1c3", "b1c3 g8f6 g1f3", "g1f3 g8f6 b1c3 h8g8 a2a3 g8h8", "g1f3 g8f6 a2a3 h8g8 b1c3 g8h8",
             "e2e4 a7a6 e4e5 d7d5", "e2e4 d7d5 e4e5 a7a6", "e2e4", "e2e3"]
    said = replies(talk(model, *(line for moves in lines
                                 for line in (f"position startpos moves {moves}", "hash"))))
    assert all(re.fullmatch("[0-9a-f]{8}", reply[1]) and reply[0] == "hash" for reply in said)
    a, b, no_castling, same, en_passant, none, *rest = (reply[1] for reply in said)
    assert a == b and no_castling == same
    assert len({a, no_castling, en_passant, none, *rest}) == 6


def test_special_moves_and_results(model):  # noqa: F811
    castle_ep = "e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 g7g6 f1e2 f8g7 e1g1 e8g8 d6c7 a6a5 c7d8n"
    assert replies(talk(model, f"position startpos moves {castle_ep}", "go nodes 50"))
    promotion = "fen 7k/P7/8/8/8/8/8/K7 w - - 0 1"
    mate, none, mated, stale = replies(talk(
        model, "position fen 6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1", "go nodes 1000",
        "position fen 6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1 moves a1a8", "go nodes 1000",
        f"position {promotion} moves a7a8q", "go nodes 0 depth 1",
        "position fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", "go nodes 5"))
    assert mate[1] == "a1a8" and mate[3] == "29999"
    assert none == "move 0000 score -30000 nodes 0 depth 0".split()
    assert mated[1] != "0000"
    assert stale == "move 0000 score 0 nodes 0 depth 0".split()
    reply, = replies(talk(model, "position fen 6k1/P7/6K1/8/8/8/8/8 w - - 0 1", "go nodes 300"))
    assert reply[1] == "a7a8q"


def test_long_game_through_the_match_engine(model):  # noqa: F811
    rng = random.Random(7)
    while True:                                 # a random game of 400 half-moves
        board = chess.Board()
        while len(board.move_stack) < 400 and any(board.legal_moves):
            board.push(rng.choice(list(board.legal_moves)))
        if any(board.legal_moves) and len(board.move_stack) == 400:
            break
    engine = engines.make_engine(f"model:{model}:200")
    engine.new_game([m.uci() for m in board.move_stack])
    move, nodes = engine.go()
    assert move in board.legal_moves and 0 < nodes <= 200
    engine.close()


@pytest.mark.parametrize("line", [
    "", "hello", "new game", "quit now", "option", "option pvs", "option nonsense 1", "option pvs x",
    "option pvs 256", "option pvs 2", "option pvs -1",
    "position", "position start", "position startposmoves", "position startpos e2e4",
    "position fen", "position fen 8/8/8/8/8/8/8/8 w - - 0 1",
    "position fen k7/8/8/8/8/8/8/K7 w - - 0 1 e2e4",
    "position startpos moves e2e5", "position startpos moves e2e4 e2e4",
    "position startpos moves e2e4q", "position startpos moves e7e5",
    "position startpos moves 0000",
    "position fen 7k/P7/8/8/8/8/8/K7 w - - 0 1 moves a7a8",
    "go", "go nodes", "go nodes x", "go nodes -1", "go nodes 5x", "go nodes 4294967296",
    "go nodes 0", "go depth 3", "go nodes 5 depth", "go nodes 5 depth 0", "go nodes 5 depth 33",
    "go nodes 5 depth 2 now", "go nodes 5 time 3",
])
def test_errors_stop_the_engine(model, line):  # noqa: F811
    result = talk(model, "new", line, "go nodes 5")
    assert result.returncode != 0 and result.stderr and not result.stdout


def test_a_line_with_a_nul_byte_is_an_error(model):  # noqa: F811
    result = talk(model, "position startpos moves e2e4\0 e7e5", "go nodes 5")
    assert result.returncode != 0 and result.stderr and not result.stdout
