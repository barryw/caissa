import re
import shutil
import subprocess
import sys
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import engines  # noqa: E402
import leo  # noqa: E402
from leo import LeoFault, LeoGame, LeoMissing, Look  # noqa: E402
from run_match import play_game  # noqa: E402
from test_match import Fake  # noqa: E402

LEVELS = ["15 s a move", "60 s a move", "game in 5 min", "15 min + 10 s", "game in 60 min", "40/2h, 20/1h",
          "depth 4", "5 s a move"]
SECOND = leo.CPU_HZ
ROM = b"".join(bytes([code + 1 if code != 32 else 0] * 8) for code in range(128))
LETTERS = leo.alphabet(ROM)


def code(letter):
    return 100 if letter == "_" else ord(letter) - 96 if letter.islower() else ord(letter)


def draw(board, status="Your move", line="", clocks=(0, 0), marks=()):
    """Its screen: rows of text, and 3 x 3 cells for a square."""
    cells, picture, sprites = bytearray(b"\x01" * 1000), bytearray(8000), bytearray(512)
    texts = [(17, 26, status), *((row, 26, f"   {chr(48 + seconds // 600)}{seconds // 60 % 10}:{seconds % 60:02} +1")
                                 for row, seconds in zip((1, 18), clocks))]
    for row, column, text in texts:
        for n, letter in enumerate(text):
            at = 8 * (40 * row + column + n)
            picture[at:at + 8] = ROM[8 * code(letter):8 * code(letter) + 8]
    for square in chess.SQUARES:
        piece, light = board.piece_at(square), chess.BB_SQUARES[square] & chess.BB_LIGHT_SQUARES
        at = (7 - square // 8) * 120 + 1 + 3 * (square % 8)
        outline = piece and piece.color and light
        for n in range(9):
            cell = at + n // 3 * 40 + n % 3
            corner = n in (0, 2, 6, 8)
            cells[cell] = (0xE0 if corner and square in marks else 0x10 if piece and piece.color and not light else 0) \
                | (1 if light else 8)
            dots = (0x20 if outline else 0x10) + piece.piece_type if piece else 0
            picture[8 * cell:8 * cell + 8] = bytes([dots | (0xC0 if corner and square in marks else 0)] * 8)
    for n, letter in enumerate(line):
        for row in range(8):
            sprites[64 * (n // 3) + n % 3 + 3 * row] = ROM[8 * code(letter) + row]
    return Look(bytes(cells), bytes(picture), bytes(sprites), LETTERS)


class FakeVice:
    """The program as its README and its screen show it, without a C64. replies are its moves; keys
    whose number is in lose do not arrive."""

    replies: list[str] = []
    lose: tuple[int, ...] = ()
    spoil = None                # called with the board after its move is made
    stuck = False               # it never ends a search
    says = None                 # instead of what is so

    def __init__(self):
        self.board, self.level = chess.Board(), 0
        self.on = {"book": True, "ponder": True, "sound": True}
        self.said, self.both, self.plays, self.closed, self.resting = "", False, False, False, False
        self.typed, self.time, self.keys, self.stops, self.replies = "", 1000, [], [], list(self.replies)
        self.warps, self.clocks, self.watched, self.thinking = [], [0, 0], None, False

    # what the driver uses
    def learn(self):
        pass

    def tap(self, *names, hold=0):
        assert not self.resting
        self.keys.append("+".join(names))
        if len(self.keys) in self.lose:
            return
        name = {"Shift_L+F1": "F2"}.get("+".join(names), names[-1])
        self.said = ""
        if name in ("F2", "m"):
            what = {"F2": "book", "m": "sound"}[name]
            self.on[what] = not self.on[what]
            self.said = f"{what} {'on' if self.on[what] else 'off'}"
        elif name == "p":
            self.on["ponder"] = not self.on["ponder"]
        elif name == "F5":
            self.level = (self.level + 1) % len(LEVELS)
            self.said = LEVELS[self.level]
        elif name == "minus":
            assert not self.board.move_stack
            self.both = True
        elif name == "F1":
            assert not self.plays, "F1 twice"
            self.plays = True
            self.think()
        elif name == "BackSpace":
            self.typed = self.typed[:-1]
        elif name == "Return":
            typed, self.typed = self.typed, ""
            try:
                self.board.push_uci(typed)
            except ValueError:
                self.typed, self.said = typed, "no such move"
            else:
                if (self.plays or not self.both) and not self.board.is_game_over():
                    self.think()
        else:
            self.typed += name

    def think(self):
        self.thinking = True
        if self.watched:                # the panel is drawn before it says so, and then again
            self.stops += [(True, self.time - 100), (True, self.time)]

    def stop(self, seconds):
        assert self.watched == leo.DRAWN
        if not self.stops and self.thinking and not self.stuck:
            self.time += 12 * SECOND
            self.clocks[self.board.turn] += 12
            self.thinking = False
            self.board.push_uci(self.replies.pop(0))
            if self.spoil:
                self.spoil()
            self.stops.append((True, self.time))
        self.time += 0 if self.stops else int(seconds * SECOND * 10)
        return self.stops.pop(0) if self.stops else None

    def clock(self):
        return self.time

    def warp(self, on):
        self.warps.append(on)

    def watch(self, address):
        self.watched = address

    def run(self):
        pass

    def rest(self):
        self.resting = True

    def wake(self):
        self.resting = False

    def close(self):
        self.closed = True

    def look(self):
        assert not self.resting
        board = self.board
        end = ("1-0 mate" if board.turn == chess.BLACK else "0-1 mate") if board.is_checkmate() else \
            "1/2 stalemate" if board.is_stalemate() else ""
        status = self.says or end or self.said or (
            "Thinking 4  d5" if self.thinking else "Your move" + ("  pon" if self.on["ponder"] else ""))
        return draw(board, status, "" if self.thinking else self.typed + "_" if self.typed else
                    ("White" if board.turn else "Black") + " to move", self.clocks,
                    board.move_stack and (board.peek().from_square, board.peek().to_square))


@pytest.fixture(autouse=True)
def quick(monkeypatch):
    monkeypatch.setattr(LeoGame, "hold", 0)
    monkeypatch.setattr(LeoGame, "patience", 0.1)


def game(opening="", replies="", level="15", **settings):
    fake = type("Set", (FakeVice,), {"replies": replies.split(), **settings})
    return LeoGame(opening.split(), level, vice=fake)


def test_every_position_is_read_from_the_dots():
    pieces = leo.Pieces(draw(chess.Board()))
    for fen in ("r3k2r/8/8/3qQ3/3Qq3/8/8/R3K2R w KQkq - 0 1", "8/8/3k4/8/8/4K3/8/8 w - - 0 1",
                "8/8/3k4/8/8/3K4/8/8 w - - 0 1", "nbrqkpPN/pppppppp/8/8/8/8/PPPPPPPP/KQRBNNBR w - - 0 1"):
        board = chess.Board(fen)
        assert pieces.read(draw(board)) == board.board_fen()
        assert pieces.read(draw(board, marks=chess.SQUARES)) == board.board_fen()


def test_a_board_that_is_being_drawn_is_no_board():
    pieces = leo.Pieces(draw(chess.Board()))
    look = draw(chess.Board())
    half = bytearray(look.picture)
    half[8 * (6 * 3 * 40 + 41 + 1)] ^= 0xFF           # a2, its middle
    assert pieces.read(Look(look.cells, bytes(half), look.sprites, LETTERS)) is None
    with pytest.raises(LeoFault, match="new game"):
        leo.Pieces(draw(chess.Board("8/8/3k4/8/8/4K3/8/8 w - - 0 1")))


def test_the_text_and_the_clocks():
    look = draw(chess.Board(), "Thinking 3  f6", "e2e4_", (61, 754))
    assert (look.status, look.line) == ("Thinking 3  f6", "e2e4_")
    assert (look.clock(chess.BLACK), look.clock(chess.WHITE)) == (61, 754)
    assert "Thinking" in str(look) and str(look).endswith("e2e4_")


def test_its_clock_shows_no_number_from_100_minutes_on():
    """The tens of the minutes, 10, 11 and so on, are the characters after "9" there. That is no fault of the game."""
    look = draw(chess.Board(), clocks=(0, 6680))
    assert look.row(18, 26).startswith("   ;1:20") and look.clock(chess.WHITE) is None
    g = game("e2e4 e7e5", "g1f3 f1c4")
    g.vice.clocks[chess.WHITE] = 5990           # 12 s more is over it
    assert g.reply()[1] == 12 * SECOND and g.log[0].endswith("clock :0:02 charged - depth 0")
    g.push("b8c6")
    g.vice.spoil = lambda: g.vice.clocks.__setitem__(chess.WHITE, 3)
    g.reply()
    assert g.log[1].endswith("clock 00:03 charged - depth 0")


def test_every_setting_is_made_and_seen():
    g = game("e2e4 e7e5", level="tournament")
    assert g.vice.on == {"book": False, "ponder": False, "sound": False} and g.vice.both
    assert LEVELS[g.vice.level] == "40/2h, 20/1h"
    assert g.vice.warps == [False, False, True]


@pytest.mark.parametrize("key", ["Shift_L+F1", "p", "m", "F5"])
def test_a_setting_that_cannot_be_made_is_a_fault(key, monkeypatch):
    tap = FakeVice.tap
    monkeypatch.setattr(FakeVice, "tap", lambda self, *names, hold=0: "+".join(names) == key or tap(self, *names))
    with pytest.raises(LeoFault, match="cannot set"):
        game(level="tournament")


def test_a_lost_minus_is_never_a_game():
    """It would answer the first move of the opening: the set-up begins again."""
    before = len(game().vice.keys)
    with pytest.raises(LeoFault, match="is not accepted"):
        game("e2e4 e7e5", lose=(before,))


def test_the_start_is_typed_again_only_if_the_key_was_lost():
    before = len(game("e2e4 e7e5").vice.keys)
    g = game("e2e4 e7e5", "g1f3", lose=(before + 1,))
    assert g.reply()[0].uci() == "g1f3" and g.vice.keys.count("F1") == 2
    assert g.retypes == 1 and g.log[0] == "F1 typed again" and len(g.log) == 2


def test_a_start_that_shows_late_is_not_typed_again():
    """A second F1 while it thinks would spoil its search."""
    class Slow(FakeVice):
        waiting = 0

        def tap(self, *names, hold=0):
            if names == ("F1",):
                self.keys.append("F1")
                self.waiting = 100
            else:
                super().tap(*names, hold=hold)

        def look(self):
            if self.waiting:
                self.waiting -= 1
                if not self.waiting:
                    super().tap("F1")
                    self.keys.pop()
            return super().look()
    Slow.replies = ["g1f3"]
    g = LeoGame(["e2e4", "e7e5"], vice=Slow)
    assert g.reply()[0].uci() == "g1f3" and g.vice.keys.count("F1") == 1 and g.retypes == 0


def test_it_plays_either_side_after_the_opening():
    g = game("e2e4 e7e5", "g1f3 f1c4")
    move, cycles = g.reply()
    assert (move.uci(), cycles) == ("g1f3", 12 * SECOND)
    g.push("b8c6")
    assert g.reply()[0].uci() == "f1c4"
    assert g.vice.keys.count("F1") == 1
    assert g.log[0] == f"move g1f3 cycles {12 * SECOND} clock 00:12 charged 12 depth 0"
    black = game("e2e4", "e7e5")
    assert black.reply()[0].uci() == "e7e5"


def test_our_move_may_come_first():
    g = game("e2e4", "g1f3")
    g.push("e7e5")
    assert g.reply()[0].uci() == "g1f3" and g.vice.board.fen() == g.board.fen()


def test_castling_en_passant_and_every_promotion():
    g = game("e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 b8c6 f1e2 c8d7 e1g1 g7g6 d6c7 f8g7", "e8g8")
    g.push("c7d8n")
    g.reply()
    assert g.vice.board.fen() == g.board.fen() and g.vice.board.piece_type_at(chess.D8) == chess.KNIGHT
    g = game("a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6", "b7a8r")        # and one of its own
    assert g.reply()[0].uci() == "b7a8r"


@pytest.mark.parametrize("lost", range(16, 28))
def test_a_lost_key_never_plays_another_move(lost):
    g = game("e2e4 e7e5", "g1f3 f1c4", lose=(lost,))
    assert g.reply()[0].uci() == "g1f3"
    g.push("b8c6")
    assert g.reply()[0].uci() == "f1c4" and g.vice.board.fen() == g.board.fen()


def test_a_lost_key_is_counted():
    assert not game("e2e4").retypes
    keys = len(game().vice.keys)
    assert game("e2e4", lose=(keys + 2,)).retypes == 1


def test_a_return_that_shows_late_is_not_typed_again():
    """The board is looked at 20 times after RETURN; here the move stands on it at the 21st."""
    class Slow(FakeVice):
        waiting = 0

        def tap(self, *names, hold=0):
            if names == ("Return",) and not self.board.move_stack:
                self.waiting = 21
            else:
                super().tap(*names, hold=hold)

        def look(self):
            if self.waiting:
                self.waiting -= 1
                if not self.waiting:
                    super().tap("Return")
            return super().look()
    g = LeoGame(["e2e4", "e7e5"], vice=Slow)
    assert g.vice.board.fen() == g.board.fen() and g.vice.keys.count("Return") == 2


def test_a_move_that_its_board_does_not_have_is_a_fault():
    def spoil(self):
        self.board.set_piece_at(chess.A3, chess.Piece.from_symbol("Q"))
    with pytest.raises(LeoFault, match="a legal move does not come"):
        game("e2e4 e7e5", "g1f3", spoil=spoil).reply()


def test_a_board_that_is_not_ours_at_the_start_of_its_search_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.board.remove_piece_at(chess.A2)
    with pytest.raises(LeoFault, match="not ours"):
        g.reply()


def test_a_hang_is_a_fault_with_the_screen():
    with pytest.raises(LeoFault, match="(?s)its move does not come.*ply 2.*Thinking"):
        game("e2e4 e7e5", stuck=True).reply()


def test_pondering_that_is_on_again_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.on["ponder"] = True
    with pytest.raises(LeoFault, match="it ponders"):
        g.reply()


def test_the_end_that_it_tells_is_compared():
    g = game("f2f3 e7e5 g2g4", "d8h4")
    assert g.reply()[0].uci() == "d8h4" and g.log[-1].endswith("says 0-1 mate")
    for opening, reply, says in (("f2f3 e7e5 g2g4", "d8h4", "Check"), ("e2e4 e7e5", "g1f3", "1/2 draw"),
                                 ("e2e4 e7e5", "g1f3", "0-1 resigns")):
        g = game(opening, reply)
        g.vice.spoil = lambda: setattr(g.vice, "says", says)
        with pytest.raises(LeoFault, match="it says " + says):
            g.reply()


def test_a_draw_that_may_be_claimed_may_be_told_or_not():
    shuffle = "g1f3 g8f6 f3g1 f6g8 g1f3 g8f6 f3g1"
    assert game(shuffle, "f6g8").reply()[0].uci() == "f6g8"
    g = game(shuffle, "f6g8")
    g.vice.spoil = lambda: setattr(g.vice, "says", "1/2 threefold")
    assert g.reply()[0].uci() == "f6g8" and g.log[-1].endswith("says 1/2 threefold")


def test_it_rests_while_the_other_thinks():
    g = game("e2e4 e7e5", "g1f3")
    assert g.vice.resting
    g.reply()
    assert g.vice.resting


def test_what_it_says_of_the_end_is_logged(monkeypatch):
    monkeypatch.setattr(engines, "require_leo", lambda: None)
    monkeypatch.setattr(engines, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(engines, "LeoGame", lambda opening, level: game(" ".join(opening), "b8c6 g8f6", level))
    e = engines.make_engine("leo:15")
    played = play_game(Fake("d1h5 b8c6 f1c4 g8f6 h5f7".split()), e, "e2e4 e7e5".split())
    assert (played["result"], played["reason"]) == ("1-0", "checkmate")
    assert played["black_answers"][-1] == "end says 1-0 mate" and played["black_costs"] == [12 * SECOND] * 2
    vice = e.game.vice
    e.close()
    assert vice.closed and e.counters() == {"retypes": 0}


def test_a_fault_at_the_end_does_not_undo_the_game():
    g = game("f2f3 e7e5", "g2g4")
    g.reply()
    g.vice.tap = lambda *names, hold=0: None
    g.end("d8h4")
    assert g.log[-1].startswith("end fault: d8h4 is not accepted")


def test_specs_and_missing_files(monkeypatch, tmp_path):
    with pytest.raises(ValueError):
        engines.make_engine("leo:14")
    monkeypatch.setattr(leo, "PRG", tmp_path / "none.prg")
    with pytest.raises(LeoMissing, match="none.prg"):
        engines.make_engine("leo:15")
    (tmp_path / "none.prg").write_bytes(b"another version")
    monkeypatch.setattr(leo.c64program, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(leo.c64program.shutil, "which", lambda name: name)
    with pytest.raises(LeoMissing, match="not version 2026.9"):
        engines.make_engine("leo:15")


def test_the_real_program():
    """Both colours, castling, a promotion, the white king on a light square and mate, in VICE: a minute."""
    try:
        leo.require_files()
    except LeoMissing as missing:
        pytest.skip(str(missing))
    LeoGame.hold, LeoGame.patience = 0.06, 20       # not the fakes'
    for opening, ours, king in (
            ("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 e1g1", "d2d3", chess.G1),
            ("e2e4 d7d5 e4d5 c7c6 d5c6 a7a6 c6b7 a6a5 e1e2 h7h6 b7a8n h6h5", "g7g6", chess.E2)):
        g = LeoGame(opening.split())
        try:
            pids = [p.pid for p in g.vice.processes]
            assert g.vice.wake() is None and g.pieces.read(g.vice.look()) == g.board.board_fen()
            assert g.board.king(chess.WHITE) == king
            move, cycles = g.reply()
            assert 1_000_000 < cycles < 33 * SECOND
            charged, depth = map(int, re.search(r"charged (\d+) depth (\d+)", g.log[-1]).groups())
            assert abs(charged - cycles / SECOND) < 2 and depth > 1
            g.push(ours if chess.Move.from_uci(ours) in g.board.legal_moves
                   else next(iter(g.board.legal_moves)).uci())
            g.reply()
            assert g.vice.wake() is None and g.pieces.read(g.vice.look()) == g.board.board_fen()
        finally:
            g.close()
        if shutil.which("ps"):
            left = subprocess.run(["ps", "-o", "pid=", "-p", ",".join(map(str, pids))], capture_output=True, text=True)
            assert not left.stdout.split()
    g = LeoGame("f2f3 e7e5".split())
    try:
        g.push("g2g4")
        assert g.reply()[0].uci() == "d8h4" and g.log[-1].endswith("says 0-1 mate")
    finally:
        g.close()
