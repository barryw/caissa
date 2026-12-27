import re
import shutil
import socket
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import c64program  # noqa: E402
import engines  # noqa: E402
import quirkafleeg  # noqa: E402
from quirkafleeg import Look, QuirkafleegFault, QuirkafleegGame, QuirkafleegMissing, Vice  # noqa: E402
from run_match import play_game  # noqa: E402
from test_match import Fake  # noqa: E402

LEVELS = ["15 s per move", "60 s per move", "5 min game", "40/2h + 20/1h", "5 s per move"]
SECOND = quirkafleeg.CPU_HZ


class FakeVice:
    """The program as its README and its screen show it, without a C64. replies are its moves; keys
    whose number is in lose do not arrive."""

    replies: list[str] = []
    lose: tuple[int, ...] = ()
    spoil = None                # called with the board after its move is made
    says = None                 # instead of what is so, after its moves
    stuck = False               # it never ends a search

    def __init__(self):
        self.board, self.level = chess.Board(), 0
        self.on = {"book": True, "ponder": True, "sound": True, "blank": False}
        self.setup = self.plays = self.blue = self.warped = self.closed = self.asked = False
        self.cursor, self.selected, self.time, self.keys = chess.E1, None, 1000, []
        self.stops, self.replies, self.warps, self.clocks = [], list(self.replies), [], [0, 0]
        self.thinking = self.watched = self.resting = False

    # what the driver uses
    def tap(self, *names, hold=0):
        assert not self.resting
        self.keys.append("+".join(names))
        if len(self.keys) in self.lose:
            return
        # F2 alone was seen as F1 once, on a busy machine: SHIFT, which VICE adds, came too late.
        name = {"Shift_L+F1": "F2", "Shift_L+F3": "F4", "F2": "F1", "F4": "F3"}.get("+".join(names), names[-1])
        if self.asked:
            self.promote(name)
        elif self.setup:
            self.setup = name != "Return"
        elif name in ("F2", "p", "m", "F4"):
            what = {"F2": "book", "p": "ponder", "m": "sound", "F4": "blank"}[name]
            self.on[what] = not self.on[what]
            self.blue = self.on["blank"]
        elif name == "F5" and not self.board.move_stack:
            self.level = (self.level + 1) % len(LEVELS)
        elif name == "s":
            self.setup = True
        elif name == "F1":
            self.plays = True
            self.think()
        elif name in list("abcdefgh"):
            self.go_to(chess.square(ord(name) - 97, chess.square_rank(self.cursor)), False)
        elif name in list("12345678"):
            self.go_to(chess.square(chess.square_file(self.cursor), int(name) - 1), True)
        elif name == "Return" and self.selected is not None:
            move = chess.Move(self.selected, self.cursor)
            if self.board.piece_type_at(move.from_square) == chess.PAWN and chess.square_rank(move.to_square) in (0, 7):
                self.asked = move
            else:
                self.play(move)

    def go_to(self, square, typed):
        self.cursor = square
        if typed and self.board.color_at(square) == self.board.turn:
            self.selected = square

    def promote(self, name):
        self.asked.promotion = {"q": 5, "r": 4, "b": 3, "n": 2}[name]
        move, self.asked = self.asked, False
        self.play(move)

    def play(self, move):
        if move in self.board.legal_moves:
            self.board.push(move)
            self.selected = None
            if self.plays and not self.board.is_game_over():
                self.think()

    def think(self):
        assert self.watched
        self.thinking = True
        self.time += 40_000
        self.stops.append((not self.on["blank"], self.time))

    def stop(self, seconds):
        if not self.stops and self.thinking and not self.stuck:
            self.time += 12 * SECOND
            self.stops.append((True, self.time))
            self.clocks[self.board.turn] += 12
            self.thinking = self.blue = False
            self.board.push_uci(self.replies.pop(0))
            if self.spoil:
                self.spoil()
        self.time += 0 if self.stops else int(seconds * SECOND * 10)
        return self.stops.pop(0) if self.stops else None

    def clock(self):
        return self.time

    def warp(self, on):
        self.warps.append(on)

    def watch(self):
        self.watched = True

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
        cells, colours = bytearray(b" " * 1000), bytearray(b"\xf1" * 1000)
        for square in chess.SQUARES:
            piece = self.board.piece_at(square)
            rank, file = divmod(square, 8)
            for n in range(9):
                at = (7 - rank) * 120 + n // 3 * 40 + 1 + 3 * file + n % 3
                cells[at] = 100 + 2 * (piece.piece_type if piece else 0) + (rank + file) % 2
                colours[at] = 0xA8 if piece and not piece.color else 0x59
        status = ("SETUP: WHITE" if self.setup else "THINKING..." if self.thinking else
                  "CHECKMATE" if self.board.is_checkmate() else "STALEMATE" if self.board.is_stalemate() else
                  "DRAW: 50 MV." if self.board.is_fifty_moves() else "CHECK" if self.board.is_check() else "YOUR MOVE")
        if self.says and self.plays and not self.thinking:
            status = self.says
        off = not self.on["ponder"], not self.on["sound"]
        for row, text in ((4, f" Black 0:00:{self.clocks[0]:02}"), (6, status), (7, "Equal"), (16, LEVELS[self.level]),
                          (15, {(1, 1): "Pond+snd off", (1, 0): "Ponder off", (0, 1): "Sound off"}.get(off, "")),
                          (17, f"Book {'on' if self.on['book'] else 'off'}"), (19, f">White 0:00:{self.clocks[1]:02}")):
            for n, c in enumerate(text):
                cells[row * 40 + (26 if row in (4, 19) else 27) + n] = ord(c) - 96 if c.islower() else ord(c)
        vic = bytearray(0x2F)
        for number, square in ((0, self.cursor), (3, self.selected)):
            if square is not None:
                vic[2 * number:2 * number + 2] = 0x20 + 24 * (square % 8), 0xDC - 24 * (square // 8)
                vic[0x15] |= 1 << number
        vic[0x20] = 0xF6 if self.blue else 0xF0
        return Look(bytes(cells), bytes(colours), bytes(vic))


@pytest.fixture(autouse=True)
def quick(monkeypatch):
    monkeypatch.setattr(QuirkafleegGame, "hold", 0)
    monkeypatch.setattr(QuirkafleegGame, "patience", 0.1)


def game(opening="", replies="", level="15", **settings):
    fake = type("Set", (FakeVice,), {"replies": replies.split(), **settings})
    return QuirkafleegGame(opening.split(), level, vice=fake)


def test_every_setting_is_made_and_seen():
    g = game("e2e4 e7e5", level="tournament")
    assert g.vice.on == {"book": False, "ponder": False, "sound": False, "blank": True}
    assert LEVELS[g.vice.level] == "40/2h + 20/1h"
    assert g.vice.warps == [False, True]            # the opening at the speed of a C64


@pytest.mark.parametrize("key", ["Shift_L+F1", "p", "m", "Shift_L+F3", "F5"])
def test_a_setting_that_cannot_be_made_is_a_fault(key, monkeypatch):
    tap = FakeVice.tap
    monkeypatch.setattr(FakeVice, "tap", lambda self, *names, hold=0: "+".join(names) == key or tap(self, *names))
    with pytest.raises(QuirkafleegFault, match="cannot set"):
        game(level="tournament")


def test_a_fault_before_the_game_begins_starts_again_and_is_logged():
    made = []

    class Once(FakeVice):
        def __init__(self):
            super().__init__()
            made.append(self)
            if len(made) == 1:
                self.board.push_uci("b2b3")
    g = QuirkafleegGame(["e2e4"], vice=Once)
    assert len(made) == 2 and made[0].closed and not made[1].closed
    assert [line.split(",")[0] for line in g.log] == ["set up again: this is not the board of a new game\n" + str(made[0].look()).split(",")[0]]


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
    g = QuirkafleegGame(["e2e4", "e7e5"], vice=Slow)
    assert g.reply()[0].uci() == "g1f3" and g.vice.keys.count("F1") == 1 and g.retypes == 0


def test_a_start_that_only_the_last_look_brings_is_not_typed_again():
    """VICE may already stand at the stop of its search while the screen still says "Your move"."""
    class Late(FakeVice):
        looks = None

        def tap(self, *names, hold=0):
            if names == ("F1",):
                self.keys.append("F1")
                self.looks = 0
            else:
                super().tap(*names, hold=hold)

        def look(self):
            shown = super().look()
            if self.looks is not None:
                self.looks += 1
                if self.looks == 201:
                    super().tap("F1")
                    self.keys.pop()
            return shown
    Late.replies = ["g1f3"]
    g = QuirkafleegGame(["e2e4", "e7e5"], vice=Late)
    assert g.reply()[0].uci() == "g1f3" and g.vice.keys.count("F1") == 1 and g.retypes == 0


def test_it_plays_either_side_after_the_opening():
    g = game("e2e4 e7e5", "g1f3 f1c4")
    move, cycles = g.reply()
    assert (move.uci(), cycles) == ("g1f3", 12 * SECOND)
    g.push("b8c6")
    assert g.reply()[0].uci() == "f1c4"
    assert g.vice.keys.count("F1") == 1
    assert g.log[0] == f"move g1f3 cycles {12 * SECOND} clock 12 charged 12 score Equal"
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


@pytest.mark.parametrize("lost", range(9, 21))
def test_a_lost_key_never_plays_another_move(lost):
    g = game("e2e4 e7e5", "g1f3", lose=(lost,))
    assert g.reply()[0].uci() == "g1f3" and g.vice.board.fen() == g.board.fen()


def test_a_lost_key_is_counted():
    assert not game("e2e4").retypes
    keys = len(game().vice.keys)
    assert game("e2e4", lose=(keys + 2,)).retypes == 1


def test_a_move_that_its_board_does_not_have_is_a_fault():
    def spoil(self):
        self.board.set_piece_at(chess.A3, chess.Piece.from_symbol("Q"))
    with pytest.raises(QuirkafleegFault, match="a legal move does not come"):
        game("e2e4 e7e5", "g1f3", spoil=spoil).reply()


def test_a_board_that_is_not_ours_at_the_start_of_its_search_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.board.remove_piece_at(chess.A2)
    with pytest.raises(QuirkafleegFault, match="not ours"):
        g.reply()


def test_a_search_with_the_screen_on_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.on["blank"] = False
    with pytest.raises(QuirkafleegFault, match="but the other"):
        g.reply()


def test_a_hang_is_a_fault_with_the_screen():
    with pytest.raises(QuirkafleegFault, match="(?s)its move does not come.*ply 2.*THINKING"):
        game("e2e4 e7e5", stuck=True).reply()


def test_a_mate_that_it_does_not_see_is_a_fault():
    g = game("f2f3 e7e5 g2g4", "d8h4")
    g.vice.spoil = lambda: g.vice.board.pop() and g.vice.board.push(chess.Move.from_uci("d8h4"))
    assert g.reply()[0].uci() == "d8h4" and g.log[-1].endswith("says CHECKMATE")
    g = game("f2f3 e7e5 g2g4", "d8h4")
    g.vice.board.is_checkmate = lambda: False
    with pytest.raises(QuirkafleegFault, match="it says CHECK"):
        g.reply()


@pytest.mark.parametrize("says", ["OUT", "CHECKMATE", "DRAW: REPET.", "DRAW: 50 MV.", "STALEMATE", "SETUP: WHITE"])
def test_an_end_that_is_none_is_a_fault_at_once_with_its_word(says):
    with pytest.raises(QuirkafleegFault, match=f"it says {says}, ply 3"):
        game("e2e4 e7e5", "g1f3", says=says).reply()


@pytest.mark.parametrize("moved", [True, False])
@pytest.mark.parametrize("says", ["TIME", "WHITE: TIME"])
def test_its_loss_on_time_is_scored_as_one(moved, says, monkeypatch):
    monkeypatch.setattr(QuirkafleegGame, "patience", 1000)
    monkeypatch.setattr(engines, "require_quirkafleeg", lambda: None)
    monkeypatch.setattr(engines, "x64sc", lambda: "x64sc")

    def make(opening, level):
        g = game(" ".join(opening), "g1f3", level, says=says)
        if not moved:
            g.vice.spoil = g.vice.board.pop
        return g
    monkeypatch.setattr(engines, "QuirkafleegGame", make)
    played = play_game(engines.make_engine("quirkafleeg:tournament"), Fake([]), "e2e4 e7e5".split())
    assert (played["result"], played["forfeit"], played["forfeit_colour"]) == ("0-1", "time", chess.WHITE)
    assert played["white_answers"][-1].startswith(f"lost on time, it says {says}")


def test_an_unknown_word_without_a_move_is_a_fault_at_once(monkeypatch):
    monkeypatch.setattr(QuirkafleegGame, "patience", 1000)
    g = game("e2e4 e7e5", "g1f3", says="OUT")
    g.vice.spoil = g.vice.board.pop
    with pytest.raises(QuirkafleegFault, match="it says OUT, ply 2"):
        g.reply()


def test_a_draw_that_is_one_is_no_fault():
    g = game("g1f3 g8f6 f3g1 f6g8 g1f3 g8f6 f3g1", "f6g8", says="DRAW: REPET.")
    assert g.reply()[0].uci() == "f6g8" and g.log[-1].endswith("says DRAW: REPET.")


def test_it_rests_while_the_other_thinks():
    g = game("e2e4 e7e5", "g1f3")
    assert g.vice.resting
    g.reply()
    assert g.vice.resting


def test_what_it_says_of_the_end_is_logged(monkeypatch):
    monkeypatch.setattr(engines, "require_quirkafleeg", lambda: None)
    monkeypatch.setattr(engines, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(engines, "QuirkafleegGame",
                        lambda opening, level: game(" ".join(opening), "b8c6 g8f6", level))
    q = engines.make_engine("quirkafleeg:15")
    played = play_game(Fake("d1h5 b8c6 f1c4 g8f6 h5f7".split()), q, "e2e4 e7e5".split())
    assert (played["result"], played["reason"]) == ("1-0", "checkmate")
    assert played["black_answers"][-1] == "end says CHECKMATE" and played["black_costs"] == [12 * SECOND] * 2
    vice = q.game.vice
    q.close()
    assert vice.closed and q.counters() == {"retypes": 0}


def test_a_fault_at_the_end_does_not_undo_the_game():
    g = game("f2f3 e7e5", "g2g4")
    g.reply()
    g.vice.tap = lambda *names, hold=0: None
    g.end("d8h4")
    assert g.log[-1].startswith("end fault: d8h4 is not accepted")


def test_specs_and_missing_files(monkeypatch, tmp_path):
    with pytest.raises(ValueError):
        engines.make_engine("quirkafleeg:14")
    monkeypatch.setattr(quirkafleeg, "PRG", tmp_path / "none.prg")
    with pytest.raises(QuirkafleegMissing, match="none.prg"):
        engines.make_engine("quirkafleeg:15")
    (tmp_path / "none.prg").write_bytes(b"another version")
    monkeypatch.setattr(c64program, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(c64program.shutil, "which", lambda name: name)
    with pytest.raises(QuirkafleegMissing, match="not version 1.4.0"):
        engines.make_engine("quirkafleeg:15")


@pytest.fixture
def monitor():
    """A Vice with only its socket, and the other end of it."""
    vice = object.__new__(Vice)
    vice.socket, other = socket.socketpair()
    vice.buffer, vice.stops, vice.running = b"", [], False
    yield vice, other
    vice.socket.close()
    other.close()


def test_shift_is_down_before_its_key_and_after_it(monitor, monkeypatch):
    vice, done = monitor[0], []
    vice.display = 1
    vice.x = SimpleNamespace(XStringToKeysym=lambda name: name, XKeysymToKeycode=lambda display, name: name.decode(),
                             XSync=lambda *_: done.append("sync"))
    vice.test = SimpleNamespace(XTestFakeKeyEvent=lambda display, code, down, delay: done.append((code, down)))
    monkeypatch.setattr(quirkafleeg.time, "sleep", lambda seconds: done.append(seconds))
    vice.tap("Shift_L", "F1", hold=2)
    assert done == [("Shift_L", 1), "sync", 2, ("F1", 1), "sync", 2, ("F1", 0), "sync", 2, ("Shift_L", 0), "sync", 2]


START = (b"#1 (Stop on store d011)   34/$022,  15/$0f\n.C:abde  8D 11 D0    STA $D011      - A:0B X:00 Y:06 "
         b"SP:f0 ..-....C  259422045\n(C:$abe1) ")
END = START.replace(b"A:0B", b"A:1B").replace(b"259422045", b"270811651")


def test_the_monitor_tells_both_ends_of_a_search(monitor):
    vice, other = monitor
    other.sendall(START)
    assert vice.stop(1) == (False, 259422045)
    other.sendall(END[:60])
    assert vice.stop(0.01) is None
    other.sendall(END[60:])
    assert vice.stop(1) == (True, 270811651)
    assert other.recv(100) == b"x\nx\n"


def test_a_stop_that_meets_a_command_is_not_lost(monitor):
    vice, other = monitor
    other.sendall(END + b"Stopwatch:  270811651\n(C:$abe1) (C:$abe1) ")
    assert vice.clock() == 270811651 and vice.stop(1) == (True, 270811651)


def test_memory_is_what_the_columns_say_and_not_the_text_beside_them(monitor):
    vice, other = monitor
    other.sendall(b"(C:$abe1) >C:e400  20 7c 7d 7e  6a 6b 6c 71  72 73 93 94  95 9a 9b 9c    a0 ab 5c \n"
                  b">C:e410  77 78 79                                              xyz\n(C:$abe1) ")
    assert vice.memory(0xE400, 19).hex(" ") == "20 7c 7d 7e 6a 6b 6c 71 72 73 93 94 95 9a 9b 9c 77 78 79"


def test_a_vice_that_is_gone_is_a_fault(monitor):
    vice, other = monitor
    other.close()
    with pytest.raises((QuirkafleegFault, OSError)):
        vice.clock()


def test_the_real_program():
    """Both colours, castling and the settings, in VICE: some seconds."""
    try:
        quirkafleeg.require_files()
    except QuirkafleegMissing as missing:
        pytest.skip(str(missing))
    QuirkafleegGame.hold, QuirkafleegGame.patience = 0.03, 20       # not the fakes'
    for opening, ours in (("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 e1g1", "d2d3"), ("e2e4 f7f6", "g7g6")):
        g = QuirkafleegGame(opening.split())
        try:
            pids = [p.pid for p in g.vice.processes]
            move, cycles = g.reply()
            assert 1_000_000 < cycles < 31 * SECOND
            clock, charged = map(int, re.search(r"clock (\d+) charged (\d+)", g.log[-1]).groups())
            assert abs(charged - cycles / SECOND) < 2 and clock - charged < 30
            g.push(ours if chess.Move.from_uci(ours) in g.board.legal_moves
                   else next(iter(g.board.legal_moves)).uci())
            g.reply()
            assert g.vice.wake() is None and g.pieces.read(g.vice.look()) == g.board.board_fen()
        finally:
            g.close()
        if shutil.which("ps"):
            left = subprocess.run(["ps", "-o", "pid=", "-p", ",".join(map(str, pids))], capture_output=True, text=True)
            assert not left.stdout.split()
