"""Thinking on the other's time: ":ponder:" in tools/match/engines.py, and guess, ponder and ahead of tools/sim/core_sim.c."""
import subprocess
import sys
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import engines  # noqa: E402
from run_match import play_game  # noqa: E402
from test_match import IMAGE, LINE, ask, core, numbers  # noqa: E402,F401

USUAL = 3_000_000
SPEC = f"asm:{IMAGE}:{USUAL}:uneven:1"
START = f"position startpos moves {LINE}"


def searched(core):     # noqa: F811
    """What the core plays there, and the lines after which it has played it."""
    lines = ["new", START, f"go uneven {USUAL}"]
    move = ask(core, lines)[0].split()[1]
    return move, [*lines, f"{START} {move}"]


def test_the_guess_is_a_legal_move_that_the_table_has(core):     # noqa: F811
    assert ask(core, ["new", START, "guess"]) == ["move 0000"]         # nothing searched yet
    move, lines = searched(core)
    guess = ask(core, [*lines, "guess"])[-1].split()[1]
    board = chess.Board()
    for uci in [*LINE.split(), move]:
        board.push_uci(uci)
    assert chess.Move.from_uci(guess) in board.legal_moves


def test_a_wrong_guess_is_taken_back(core):     # noqa: F811
    """core_sim compares the whole position with the model's after each move. The search after it is not what it was."""
    move, lines = searched(core)
    board = chess.Board()
    for uci in [*LINE.split(), move]:
        board.push_uci(uci)
    replies = [m.uci() for m in board.legal_moves]
    for guess in replies[:3]:
        after = [f"{START} {move} {replies[-1]}", f"go uneven {USUAL}"]
        *_, thought, answer = ask(core, [*lines, f"ponder {guess} cycles 2000000", *after])
        assert 1_800_000 < numbers(thought)["cycles"] <= 2_000_000
        assert numbers(answer)["making"] > 34_000 and numbers(answer)["cycles"] <= 2 * USUAL
        board.push_uci(replies[-1])
        assert chess.Move.from_uci(answer.split()[1]) in board.legal_moves
        board.pop()


def test_a_search_that_began_ahead_has_its_time_after_that(core):     # noqa: F811
    lines = ["new", START]
    plain, same = (numbers(ask(core, [*lines, f"go uneven {USUAL}{more}"])[0]) for more in ("", " ahead 1"))
    assert plain["cycles"] == same["cycles"] + 1 and plain["nodes"] == same["nodes"]
    longer = numbers(ask(core, [*lines, f"go uneven {USUAL} ahead 10000000"])[0])
    assert longer["nodes"] > 2 * plain["nodes"] and longer["cycles"] <= 2 * USUAL
    wrong = subprocess.run(core, input="new\nposition startpos\ngo nodes 5 ahead 3\n", capture_output=True, text=True)
    assert wrong.returncode == 1


class Told(engines.AsmEngine):
    """With a core that expects e7e5 and answers with the first legal move."""

    def __init__(self, way):
        super().__init__(str(IMAGE), USUAL, 1, ponder=way)
        self.sent = []

    def _send(self, line):
        self.sent.append(line)

    def _ask(self, line):
        self._send(line)
        if line == "guess":
            return ["move", "e7e5"]
        return f"move {min(m.uci() for m in self.board.legal_moves)} score 0 nodes 1 depth 1 cycles 9".split()

    def new_game(self, opening, fen=None):
        self.proc = type("P", (), {"poll": lambda self: None})()
        super().new_game(opening, fen)


@pytest.mark.parametrize("way, reply, cost, sent, ahead", [
    ("guess", "e7e5", 700_000, ["guess"], " ahead 700000"),
    ("guess", "c7c5", 700_000, ["guess", "ponder e7e5 cycles 700000"], ""),
    ("here", "e7e5", 700_000, ["go cycles 700000"], ""),
    ("guess", "e7e5", 499_999, [], "")])
def test_what_it_does_with_the_time_of_the_other(core, way, reply, cost, sent, ahead):     # noqa: F811
    engine = Told(way)
    engine.new_game(["e2e4"])
    engine.sent.clear()
    engine.push(reply, cost)
    asked = [line for line in engine.sent if not line.startswith("position")]
    assert asked == sent and all(reply not in line for line in engine.sent[:1])     # it is not told of the move
    engine.go()
    assert engine.sent[-1] == f"go uneven {USUAL}{ahead}" and engine.limit == f"uneven {USUAL}"
    engine.push(min(m.uci() for m in engine.board.legal_moves), 0)
    engine.go()
    assert engine.sent[-1] == f"go uneven {USUAL}"      # once only


def test_a_guess_that_ends_the_game_is_nothing_to_think_about(core):     # noqa: F811
    engine = Told("guess")
    engine.new_game("f2f3 a7a6 g2g4".split())           # mate by the queen
    engine._ask = lambda line, real=engine._ask: ["move", "d8h4"] if line == "guess" else real(line)
    engine.new_game("f2f3 e7e5 g2g4".split())
    engine.sent.clear()
    engine.push("a7a6", 700_000)
    assert not any(line.startswith("ponder") for line in engine.sent) and engine.board.move_stack[-1].uci() == "a7a6"


def test_a_game_with_it_is_the_same_each_time(core):     # noqa: F811
    games = []
    for _ in range(2):
        a, b = engines.make_engine(f"asm:{IMAGE}:1000000:uneven:1:ponder:guess"), engines.make_engine(f"asm:{IMAGE}:1000000")
        try:
            games.append(play_game(a, b, LINE.split()))
        finally:
            a.close()
            b.close()
    said = " ".join(games[0]["white_answers"])
    assert " hit " in said and " miss " in said and "forfeit" not in games[0]
    assert games[0]["white_answers"] == games[1]["white_answers"] and games[0]["board"] == games[1]["board"]


def test_the_spec(core):     # noqa: F811
    engine = engines.make_engine(f"{SPEC}:clock:40/7200:ponder:guess:hz:4926240")
    assert (engine.ponder, engine.hz, engine.rules, engine.predicts) == ("guess", 4926240, "40/7200", True)
    assert not engines.make_engine(SPEC).predicts
    with pytest.raises(ValueError, match="no such way"):
        engines.make_engine(f"{SPEC}:ponder:long")
