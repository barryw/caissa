"""The Mephisto MM V of tools/match/mm5.c. Most tests need its ROM, which is not in the repository: MM5_ROM names the
directory in which it lies."""
from __future__ import annotations

import hashlib
import json
import os
import random
import subprocess
import sys
from pathlib import Path

import chess
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/match"))
import clock  # noqa: E402
import engines  # noqa: E402
import mm5  # noqa: E402
import run_match  # noqa: E402
from mm5 import HZ, ROM_SHA1  # noqa: E402


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    out = tmp_path_factory.mktemp("mm5") / "mm5"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(ROOT / "tools/match/mm5.c"), "-o", str(out)], check=True)
    return out


@pytest.fixture(scope="module")
def rom():
    folder = os.environ.get("MM5_ROM")
    for path in Path(folder).iterdir() if folder else ():
        if path.is_file() and hashlib.sha1(path.read_bytes()).hexdigest() == ROM_SHA1:
            return path
    pytest.skip("no ROM of the Mephisto MM V: set MM5_ROM")


def tell(built, rom, *lines):
    return subprocess.run([str(built), str(rom)], input="\n".join(lines) + "\n", timeout=30, capture_output=True, text=True)


def test_no_rom(built, tmp_path):
    done = tell(built, tmp_path / "none")
    assert (done.returncode, done.stdout, done.stderr.count("\n")) == (1, "", 1)


def test_starts(built, rom):
    done = tell(built, rom, "new", "display", "quit", "nonsense")
    assert (done.returncode, done.stdout.splitlines()) == (0, ["ok", "display PLAY"]), done.stderr


def answers(built, rom, *lines):
    done = tell(built, rom, *lines)
    assert done.returncode == 0, done.stderr
    return done.stdout.splitlines()


def test_answers(built, rom):
    said = answers(built, rom, "new", "level 1", "move e2e4", "go")
    assert said[:3] == ["ok", "ok LE 1", "ok"]
    word, uci, cycles, count = said[3].split()
    board = chess.Board()
    board.push_uci("e2e4")
    assert (word, cycles) == ("bestmove", "cycles") and chess.Move.from_uci(uci) in board.legal_moves
    assert 1 < int(count) / HZ < 60         # it has no book: that would answer at once


def test_the_tournament_level(built, rom):
    assert answers(built, rom, "new", "level tournament")[-1] == "ok LE 6"


def test_it_goes_on(built, rom):
    """Several moves of a game, with the machine as Black and as White."""
    for ours in (["e2e4", "d2d4", "g1f3"], []):
        board, lines = chess.Board(), ["new", "level 1"]
        for i in range(3):
            if ours:
                lines.append(f"move {ours[i]}")
                board.push_uci(ours[i])
            lines.append("go")
            said = answers(built, rom, *lines)[-1].split()
            assert said[0] == "bestmove" and board.is_legal(chess.Move.from_uci(said[1])), (lines, said)
            board.push_uci(said[1])
            if not ours:
                reply = min(m.uci() for m in board.legal_moves)
                lines.append(f"move {reply}")
                board.push_uci(reply)


# Moves of both sides, and then a legal one that shows that the machine has the position.
@pytest.mark.parametrize("line", [
    "e2e4 e7e5 g1f3 b8c6 f1b5 g8f6 e1g1 f8e7 f1e1 e8g8 a2a3 f8e8",         # both castle short
    "d2d4 d7d5 b1c3 b8c6 c1f4 c8f5 d1d2 d8d7 e1c1 e8c8 d1e1 d8e8",         # and long
    "e2e4 a7a6 e4e5 d7d5 e5d6 b7b5 d6c7 b5b4 a2a3",                       # en passant
    "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6 b7a8n h6h5 a8b6 c7b6",         # promotion to a knight, which then moves so
    "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6 b7a8q h6h5 a8b8 d8b8",
])
def test_special_moves(built, rom, line):
    board = chess.Board()
    for uci in line.split():
        board.push_uci(uci)
    said = answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line.split()), "go")
    assert set(said[2:-1]) == {"ok"}
    assert board.is_legal(chess.Move.from_uci(said[-1].split()[1])), said


def test_refuses(built, rom):
    said = answers(built, rom, "new", "level 1", "move e2e5", "move e2e4", "go")
    assert said[2:4] == ["refused", "ok"] and said[4].startswith("bestmove ")
    line = "a2a3 b7b5 a3a4 b5b4 a4a5 b4b3 a5a6 b3c2 h2h3".split()
    said = answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line), "go", "move a1a8", "move e1f1",
                   "move e1d1", "go")
    assert said[-4:-1] == ["refused", "refused", "ok"] and said[-1].startswith("bestmove ")


def test_ends(built, rom):
    lines = ["new", "level 1", *(f"move {uci}" for uci in "f2f3 e7e5 g2g4 d8h4".split()), "go"]
    assert answers(built, rom, *lines)[-1].startswith("over mate ")


SHUFFLE = "g1f3 g8f6 f3g1 f6g8 g1f3 g8f6 f3g1 f6g8"
STALEMATE = "e2e3 a7a5 d1h5 a8a6 h5a5 h7h5 h2h4 a6h6 a5c7 f7f6 c7d7 e8f7 d7b7 d8d3 b7b8 d3h7 b8c8 f7g6 c8e6"


@pytest.mark.parametrize("line", [SHUFFLE, STALEMATE])
def test_draws(built, rom, line):
    said = answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line.split()), "go")
    assert said[-1].startswith("over draw ")


def test_it_promotes(built, rom):
    """It takes on d1 and says into what; the time in which it is asked does not count, so it can go on."""
    line = "a2a3 b7b5 a3a4 b5b4 a4a5 b4b3 a5a6 b3c2 h2h3"
    said = answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line.split()), "go", "move e1d1", "go")
    assert said[-3].startswith("bestmove c2d1q ") and said[-2] == "ok" and said[-1].startswith("bestmove ")


def test_it_mates_by_a_promotion(built, rom):
    """Then it has no more to tell of its move."""
    line = ("c2c3 b7b6 b2b3 b8a6 f2f4 h7h6 c1a3 d7d5 a3d6 d8d6 g2g4 c8g4 d2d4 d6f4 d1d3 f4c1 d3d1 c1b2 e2e4 g4d1 "
            "e1d1 b2a1 f1c4 a1b1 d1e2 d5c4 g1h3 b1e4 e2f1 e4h1 f1e2 h1e4 e2f2 e4h4 f2f3 h4h3 f3e2 h3c3 a2a4 c4b3 "
            "e2f2 c3d4 f2e2 b3b2 e2e1 d4e3 e1f1 e3f3 f1e1")
    assert "bestmove b2b1q " in answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line.split()), "go")[-1]


def test_it_promotes_in_a_mate_that_it_has_announced(built, rom):
    """Then INFO has its line without the piece."""
    line = ("g1h3 g8f6 b1c3 f6g8 a1b1 g7g6 e2e4 d7d6 f1c4 c8h3 g2h3 b8c6 e1g1 f8g7 d2d3 c6a5 d1f3 a5c4 d3c4 g8f6 "
            "e4e5 d6e5 f3b7 e8g8 f1d1 d8c8 b7c8 f8c8 c1e3 a7a5 c3d5 f6d5 d1d5 c8d8 b1e1 f7f5 d5d8 a8d8 g1g2 g8f7 "
            "b2b3 e5e4 e3f4 d8d7 g2g3 e7e5 f4c1 f7e6 g3g2 g7f8 e1e2 d7d1 c1b2 g6g5 a2a3 d1d7 b2c3 f8a3 c3a5 a3c1 "
            "c4c5 c7c6 a5b4 c1f4 e2e1 h7h5 b4c3 h5h4 c3a5 f4d2 a5d2 d7d2 c2c3 e6d5 g2g1 d2d3 g1g2 d5c5 e1c1 e4e3 "
            "c1e1 d3c3 f2e3 c3b3 e1e2 c5d5 e2e1 b3b2 g2g1 d5e4 e1c1 e4e3 c1c3 e3f4 c3c6 e5e4 c6c1 e4e3 c1f1 f4e4 "
            "f1a1 f5f4 a1a4 e4f3 a4a1 f3e2 a1f1 f4f3 g1h1 g5g4 f1a1 g4h3 a1f1 e2d2 f1a1 e3e2 h1g1")
    said = answers(built, rom, "new", "level 1", *(f"move {uci}" for uci in line.split()), "go", "move a1e1", "go")
    assert said[-3].startswith("bestmove e2e1q ") and said[-2] == "ok" and said[-1].startswith("bestmove d2e1 ")


@pytest.mark.parametrize("seed", range(4))
def test_whole_games(built, rom, seed):
    """Against moves by chance, those first that are special: every answer is legal, none of ours is refused."""
    draw, board = random.Random(seed), chess.Board()
    with subprocess.Popen([str(built), str(rom)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1) as engine:
        def ask(line):
            engine.stdin.write(line + "\n")
            return engine.stdout.readline().split()

        assert ask("new") == ["ok"] and ask("level 1") == ["ok", "LE", "1"]
        while True:
            moves = list(board.legal_moves)
            special = [m for m in moves if m.promotion or board.is_capture(m) or board.is_castling(m)]
            move = draw.choice(special or moves)
            assert ask(f"move {move.uci()}") == ["ok"], board.fen()
            board.push(move)
            if board.is_game_over():
                break
            said = ask("go")
            if said[0] == "over":
                assert said[1] == "draw" and board.can_claim_draw()
                break
            assert said[0] == "bestmove" and board.is_legal(chess.Move.from_uci(said[1])), (board.fen(), said)
            board.push_uci(said[1])
            if board.is_game_over():
                break
        engine.stdin.close()
    assert engine.returncode == 0


@pytest.mark.parametrize("line", ["", "level 0", "level 7", "move", "move e2", "move i2i4", "go now", "nonsense", "move e2e4\nlevel 1"])
def test_a_line_that_means_nothing(built, rom, line):
    done = tell(built, rom, "new", line)
    assert (done.returncode, done.stderr.count("\n")) == (1, 1)


@pytest.fixture
def engine(built, rom, monkeypatch):
    monkeypatch.setattr(mm5, "SIMULATOR", built)
    made = engines.make_engine("mm5:5")
    yield made
    made.close()


def played(engine, opening, *pushed):
    engine.new_game(opening)
    said = [engine.go()]
    for uci in pushed:
        engine.push(uci, 1_000_000)
        said.append(engine.go())
    return [(move.uci(), cost) for move, cost in said]


def test_same_twice(engine):
    first = played(engine, ["e2e4", "e7e5", "g1f3"], "b1c3", "a2a3")
    assert len(first) == 3 and first == played(engine, ["e2e4", "e7e5", "g1f3"], "b1c3", "a2a3")
    assert (engine.unit, engine.hz) == ("cycles", 4_915_200)
    assert "v5.1" in engine.settings and "no library" in engine.settings


def quiet_game(plies, seed):
    """So many half-moves without a capture or a position twice, or None."""
    draw, board = random.Random(seed), chess.Board()
    while len(board.move_stack) < plies:
        for move in draw.sample(moves := list(board.legal_moves), len(moves)):
            if board.is_capture(move):
                continue
            board.push(move)
            if not (board.is_repetition(2) or board.is_game_over() or board.is_fifty_moves()):
                break
            board.pop()
        else:
            return None
    return board


def test_long_game(engine):
    """As many half-moves as a match lets a game have."""
    board = next(filter(None, (quiet_game(engines.MAX_PLIES - 1, seed) for seed in range(1000))))
    engine.new_game([m.uci() for m in board.move_stack])
    assert engine.go()[0] in board.legal_moves


def test_a_dead_simulator_is_a_crash_and_the_next_game_goes_on(engine):
    engine.new_game(["e2e4"])
    engine.proc.kill()
    engine.proc.wait()
    with pytest.raises((RuntimeError, OSError)):
        engine.go()
    assert played(engine, ["e2e4"])


def test_plays_a_match(engine, tmp_path):
    """By the match tool, against the model at few nodes."""
    model = ROOT / "build/curve/model"
    subprocess.run(["make", "-s", "-C", str(ROOT), "build/curve/model"], check=True)
    result = run_match.run_match(f"model:{model}:200", "mm5:5", [["e2e4", "e7e5"]], 0, 1, workers=1, out=tmp_path)
    assert (result["b_hz"], result["void"], len(result["games"])) == (HZ, False, 2)
    pgn = "".join(path.read_text() for path in tmp_path.rglob("*.pgn"))
    assert "illegal" not in pgn and "crash" not in pgn


class Replies(engines.Engine):
    """Never comes to a move here."""


def test_a_draw_that_only_it_sees_voids_the_game(engine):
    """It counts positions as the same that differ in who may castle. That is no loss, and no point for the other."""
    line = "g1f3 g8f6 h1g1 h8g8 g1h1 g8h8 h1g1 h8g8 g1h1 g8h8".split()
    with pytest.raises(run_match.Void, match="over.*draw"):
        run_match.play_game(engine, Replies(), line)


def test_its_clock_is_read_at_its_own_rate():
    """7,000 of its seconds for 40 moves are in time, 7,400 are not."""
    for seconds, oversteps in ((175, 0), (185, 1)):
        result = {"a": "asm:x:1", "b": "mm5:tournament", "a_hz": clock.CPU_HZ, "b_hz": HZ, "games": [
            {"opening": 0, "a_white": True, "white_costs": [1] * 40, "black_costs": [seconds * HZ] * 40}]}
        assert clock.report(result, [[]], "40/7200+40/7200")["b"]["oversteps"] == oversteps


def test_spec(built, monkeypatch, tmp_path):
    for wrong in ("mm5", "mm5:0", "mm5:x", "mm5:7", "mm5:5:5"):
        with pytest.raises(ValueError):
            engines.make_engine(wrong)
    monkeypatch.setattr(mm5, "SIMULATOR", tmp_path / "none")
    monkeypatch.setattr(mm5, "find_rom", lambda: tmp_path)
    with pytest.raises(FileNotFoundError, match="make build/mm5"):
        engines.make_engine("mm5:tournament")


def test_missing_rom(monkeypatch, tmp_path):
    (tmp_path / "other.bin").write_bytes(bytes(0x8000))
    for folder in (None, str(tmp_path)):
        monkeypatch.delenv("MM5_ROM", raising=False)
        if folder:
            monkeypatch.setenv("MM5_ROM", folder)
        with pytest.raises(FileNotFoundError, match=f"{ROM_SHA1}.*MM5_ROM"):
            engines.make_engine("mm5:tournament")


GAMES = [line.split() for line in (ROOT / "tests/mm5_games.txt").read_text().splitlines() if line[0] != "#"]


# It answers a1b1, and 448 of its interrupts later, with every piece in its place, it says Err1. MAME's machine does the
# same at the same cycle. After CL it takes its own move, and plays on.
AN_ERROR_OF_ITS_OWN = """
    tournament b1c3 g8h6 g1h3 c7c6 c3d5 h8g8 d5c3/1328229551 d7d5 d2d4/943717296 c8h3 g2h3/168522914 h6f5 e2e3/1362063439
    g7g6 a2a4/1303867557 b8d7 e3e4/1356691290 d5e4 c3e4/145585617 f8g7 c2c3/746250214 e7e5 d4d5/1447586653 d7f6
    c1g5/613513530 d8e7 d5d6/1339944874 e7e6 g5f6/1213235491 g7f6 f1c4/1179739377 e6c4 e4f6/138376869 e8f8 d6d7/1725891763
    a8d8 d1g4/773872393 c4e6 f6g8/1152939640 d8d7 g8h6/1090645586 e6d5 e1g1/672920009 f5h6 g4e2/1083145111 e5e4
    e2e3/1000500348 h6f5 e3a7/953776665 f5h4 a7b8/1044767728 f8g7 b8f4/750189096 h4f3 g1g2/548953548 g6g5 f4g3/645726810
    d5b3 g3b8/1307174660 d7d2 a1b1/774274526 f3h4 g2h1/1535079358 h4f5 b8e5/731114256
""".split()


@pytest.mark.parametrize("game", [*GAMES, AN_ERROR_OF_ITS_OWN] if os.environ.get("MM5_ALL") else GAMES[:1], ids=lambda game: game[0])
def test_as_mame(built, rom, monkeypatch, game):
    """Games in which MAME's machine showed the same at the same cycles: tools/match/mame_mm5.py."""
    monkeypatch.setattr(mm5, "SIMULATOR", built)
    level, *moves = game
    first = next(i for i, move in enumerate(moves) if "/" in move)
    engine = engines.make_engine(f"mm5:{level}")
    try:
        engine.new_game(moves[:first])
        for number, move in enumerate(moves[first:], first):
            if "/" in move:
                uci, cost = engine.go()
                assert f"{uci}/{cost}" == move, number
            else:
                engine.push(move)
    finally:
        engine.close()
