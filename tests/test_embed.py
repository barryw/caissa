"""What a host needs besides the play: legal moves, the state of the game, take-back, and a position given as
bytes. python-chess says what is right. All of a game runs inside core_sim, see play_games there; longer in
make test-exact. And the opening book, see check_book there and tools/train/make_book.py. The interface itself, log
and flags included: test_host_interface in test_core.py."""
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from random import Random

import chess
import pytest

from test_shadow import BUILD, EVAL, MADE, MODEL, ROOT, make, of_the_network, symbols

sys.path[:0] = [str(ROOT / "tools/train"), str(ROOT / "tools/match")]
import book_match  # noqa: E402
import make_book  # noqa: E402

BOOK = ROOT / ("src/book.bin" if EVAL == "curve" else f"src/book_{EVAL}.bin")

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


def check_interrupts(said, tick):
    """What core_sim says of them with TICK: as many as the cycles of the core have room for."""
    found = re.fullmatch(r"(\d+) interrupts in (\d+) cycles\n", said)
    assert found, "no interrupt came"
    count, cycles = map(int, found.groups())
    assert count > 1000 and abs(count * tick / cycles - 1) < 0.01, said


def play(image, path, lines, tick=0):
    """With an interrupt every so many cycles, if tick is not 0."""
    path.write_text("\n".join(lines) + "\n")
    result = subprocess.run([BUILD / "core_sim", image, "--games", path], env={**os.environ, "TICK": str(tick)},
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    if tick:
        check_interrupts(result.stderr, tick)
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
    made = make("image", f"{MADE}/core_sim")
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


def test_an_image_built_again_for_other_places_is_as_a_new_one(image, tmp_path):
    """In the same directory: the two commands of INTEGRATION.md, and one that moves nothing but the table and WORK."""
    places = ("BASE=0x2800 TT=0xC000 BOOK=1", "BASE=0x3800 WORK=0x2800 TT=0xC000 BOOK=1",
              "BASE=0x3800 WORK=0xC000 TT=0x2800 BOOK=1")
    for n, variables in enumerate(places):
        for where in (tmp_path / "again", tmp_path / str(n)):
            made = make("image", f"IMAGE={where}", *variables.split())
            assert made.returncode == 0, made.stdout + made.stderr
        for name in ("core.bin", "core.sym"):
            assert (tmp_path / "again" / name).read_bytes() == (tmp_path / str(n) / name).read_bytes(), variables


def ask_the_book(image, every):
    """What core_sim says of the image's book, and that it is all there; the most cycles of an answer."""
    result = subprocess.run([BUILD / "core_sim", image, "--book", str(every)], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    entries, met, outside, _, answers, _, most, stack, polls = map(int, re.findall(r"\d+", result.stdout))
    assert entries == met == len(make_book.read(BOOK)) and outside > 1000 and answers > entries
    # A search that found nothing in the book asks the callback again: the look and its own beginning are long.
    assert most <= polls <= 40000 and stack <= 48, result.stdout
    return result.stdout


@pytest.fixture(scope="module")
def with_book(image, tmp_path_factory):
    where = tmp_path_factory.mktemp("book")
    for name in ("gen_tables", "tables.s", "constants.inc"):
        shutil.copy2(image.parent / name, where)
    made = make("image", f"IMAGE={where}", "BOOK=1", "TT=0xC000")
    assert made.returncode == 0, made.stdout + made.stderr
    return where / "core"


def test_the_book_answers(with_book):
    """Every entry of it, by every way there, and nothing else; an entry with a move that is not legal does not."""
    ask_the_book(with_book, 400)


def test_all_but_the_book_is_as_without_it(image, with_book, tmp_path):
    """So a search that does not use it is the same search, cycle for cycle, but for the way into it."""
    made = make("image", f"IMAGE={tmp_path}", "WORK=0x8800", "TT=0xC000")
    assert made.returncode == 0, made.stdout + made.stderr
    without, with_it = (i.with_suffix(".bin").read_bytes() for i in (tmp_path / "core", with_book))
    names, start = symbols(with_book), symbols(with_book)["image_start"]
    changed = {start + i for i, (a, b) in enumerate(zip(without, with_it)) if a != b}
    lookup = range(symbols(image)["text_end"], names["text_end"])
    length = {names["header"] + 0x2D, names["header"] + 0x2E}
    outside = sorted(changed - set(lookup) - length)
    assert len(lookup) <= 150 and len(outside) == 2 and outside[1] == outside[0] + 1    # the JSR in search
    at = outside[0] - start
    assert without[at - 1] == with_it[at - 1] == 0x20
    assert int.from_bytes(without[at:at + 2], "little") == names["search_run"]
    assert int.from_bytes(with_it[at:at + 2], "little") == names["book_or_search"]


@of_the_network
def test_the_book_is_made_from_self_play():
    """The first entries again, whatever the number of workers; all of them in make test-exact."""
    made = make(MODEL.relative_to(ROOT))
    assert made.returncode == 0, made.stdout + made.stderr
    data = BOOK.read_bytes()
    entries = make_book.read(BOOK)
    assert len(data) == 2 + 5 * len(entries) <= 2047 and len(entries) == make_book.ENTRIES
    assert len({place for place, _ in entries}) == len(entries)
    for workers in (1, 5):
        assert make_book.pack(make_book.build(6, workers)) == b"\6\0" + data[2:32]


def test_the_book_is_graded_by_the_stockfish_that_is_named():
    said = subprocess.run([sys.executable, "-c", "import make_book; print(make_book.STOCKFISH)"], cwd=ROOT / "tools/train",
                          env={**os.environ, "STOCKFISH": "/a/stockfish"}, capture_output=True, text=True)
    assert said.stdout == "/a/stockfish\n", said.stderr


def test_the_match_with_and_without_the_book():
    """The engine takes its move from the book when it is on; a pair like one before counts once."""
    engine = book_match.BookEngine()
    for engine.on in (True, False):
        engine.new_game(["e2e4"])
        move, nodes = engine.go()
        assert engine.used == engine.on == (nodes == 0)
        place = engine.entries.get(make_book.Model().place(make_book.key(chess.Board(
            "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1"))))
        assert not engine.on or make_book.code(move) == place
    engine.close()
    pairs = [{"white": white, "games": [{"points": points, "moves": f"{white} {game} {points}", "book": 2}
                                        for game, points in enumerate(both)]}
             for white, both in ((True, (1, 0)), (True, (.5, .5)), (False, (.5, 1)), (False, (1, 0)))]
    said = book_match.summary(pairs + pairs[:1])
    assert (said["pairs"], said["distinct"], said["all"]["gain"], said["white"]["gain"]) == (5, 4, .375, .5)
    assert said["all"]["with"]["score"] == .75 and said["all"]["without"]["score"] == .375
