"""What a host needs besides the play: legal moves, the state of the game, take-back, and a position given as
bytes. python-chess says what is right. All of a game runs inside core_sim, see play_games there; longer in
make test-exact. The interface itself, log and flags included: test_host_interface in test_core.py."""
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from random import Random

import chess
import pytest

from test_shadow import BUILD, make

# Openings, and endings that random moves soon bring to each of the states.
STARTS = [chess.STARTING_FEN, "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
          "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", "4k3/8/8/8/8/8/PPPP4/4K3 b - - 0 65400",
          "8/8/8/8/8/5k2/6q1/K7 b - - 0 1", "8/2b5/8/4k3/8/3K4/8/1N3B2 w - - 60 80",
          "r3k2r/pppp1ppp/8/8/8/8/PPPP1PPP/R3K2R b KQkq - 0 1", "8/5pk1/8/8/8/8/1K1P4/8 w - - 0 1",
          "k7/8/1K6/8/8/8/8/6Q1 w - - 0 1", "8/8/8/8/8/1k6/6q1/K7 b - - 0 1"]
IN_PLAY, CHECKED, CHECKMATE, STALEMATE, REPEATED, FIFTY_MOVES, INSUFFICIENT = range(7)
PROMOTION = {None: 0, chess.QUEEN: 0, chess.ROOK: 0x08, chess.BISHOP: 0x80, chess.KNIGHT: 0x88}


def code(move):
    """As the parameter block has it: from, then to with the promotion bits, as 0x88 squares."""
    start, to = (square + (square & 56) for square in (move.from_square, move.to_square))
    return f"{start | (to | PROMOTION[move.promotion]) << 8:x}"


def state(board, legal):
    """The first that is so, in the model's order: mate, material, fifty moves, repetition."""
    if not legal:
        return CHECKMATE if board.is_check() else STALEMATE
    if board.is_insufficient_material():
        return INSUFFICIENT
    if board.halfmove_clock >= 100:
        return FIFTY_MOVES
    if board.is_repetition(3):
        return REPEATED
    return CHECKED if board.is_check() else IN_PLAY


def games(seed, count, longest=300):
    """The lines of --games. Every third game goes to and fro as often as it can, so that positions come again
    and the clock runs over 100, and every third captures what it can; a draw ends none. What is rare in random
    play is taken when it is legal."""
    random, lines = Random(seed), []
    for n in range(count):
        board = chess.Board(STARTS[n % len(STARTS)])
        lines.append(f"game {board.fen(en_passant='fen')}")
        for ply in range(longest + 1):
            legal = list(board.legal_moves)
            move = None
            if legal and ply < longest:
                move = random.choice(legal)
                back = [m for m in legal if len(board.move_stack) > 1 and m.from_square == board.move_stack[-2].to_square
                        and m.to_square == board.move_stack[-2].from_square and not board.is_capture(m)]
                slow = [m for m in legal if not board.is_zeroing(m)]
                captures = [m for m in legal if board.is_capture(m)]
                if n % 3 == 0 and back and random.random() < 0.8:
                    move = back[0]
                elif n % 3 != 2 and slow:
                    move = random.choice(slow)
                elif captures and n % 3 == 2:
                    move = random.choice(captures)
                rare = [m for m in legal if board.is_en_passant(m) or board.is_castling(m)]
                if rare and random.random() < 0.7:
                    move = random.choice(rare)
            lines.append(" ".join([str(state(board, legal)), code(move) if move else "0", *map(code, legal)]))
            if not move:
                break
            board.push(move)
    return lines


def play(image, path, lines):
    path.write_text("\n".join(lines) + "\n")
    result = subprocess.run([BUILD / "core_sim", image, "--games", path], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    return check(result.stdout)


def check(text):
    """Games, moves, searches, positions by state; then the most cycles of a take-back, without a call of the
    callback in it, of make and of legal or state, and the stack. The limits hold."""
    first, second, calls, last = text.splitlines()
    count, moves, searches, *states = map(int, re.findall(r"\d+", first))
    _, cycles, gap = map(int, re.findall(r"\d+", second))
    calls = {name: int(most) for name, most in re.findall(r"(\w+) (\d+)", calls)}
    make, state, stack = calls["make"], max(calls["legal"], calls["state"]), int(last.split()[1])
    assert gap <= 50000 and 0 < make <= 34000 and 0 < state <= 57000 and stack <= 48
    return count, moves, searches, states, cycles, gap, make, state, stack


@pytest.fixture(scope="module")
def image():
    made = make("core-image", "build/6502/core_sim")
    assert made.returncode == 0, made.stdout + made.stderr
    return BUILD / "core"


def test_games_as_python_chess_knows_them(image, tmp_path):
    """After every move the legal moves, the state and the whole position; then every move taken back, and some
    searches on the way, which have to be the model's."""
    parts = [games(2, 1, 130), *(games(seed, 10, 90) for seed in (3, 5, 7))]
    with ThreadPoolExecutor() as pool:
        played = list(pool.map(lambda i: play(image, tmp_path / str(i), parts[i]), range(len(parts))))
    count, moves, searches = (sum(p[i] for p in played) for i in range(3))
    states = [sum(p[3][i] for p in played) for i in range(7)]
    assert count == 31 and moves > 2000 and searches > 50 and all(states), states
