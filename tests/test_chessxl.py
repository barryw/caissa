import hashlib
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import chessxl  # noqa: E402
import engines  # noqa: E402
from chessxl import ChessXLFault, ChessXLGame, ChessXLMissing, ChessXLReuGame, Look  # noqa: E402
from run_match import play_game  # noqa: E402
from test_leo import LETTERS, ROM, code  # noqa: E402
from test_match import Fake  # noqa: E402

LEVELS = [f"{n:2} ({said})" for n, said in enumerate(
    " 2 SEC, 5 SEC,10 SEC,20 SEC,30 SEC,45 SEC,60 SEC,90 SEC, 2 MIN, 3 MIN, 5 MIN,10 MIN,15 MIN,30 MIN".split(","), 1)]
SIDES = ["WHITE", "BLACK", "HUMANS", "WATCH"]
SECOND = chessxl.CPU_HZ
EDITOR = "1-6=PNBRQK"


def frame(square):
    return 0x20 + 24 * chess.square_file(square), 0xDA - 24 * chess.square_rank(square)


def draw(board, status="YOUR MOVE", depth="", last="", lit=True, cursor=chess.E2, picked=None, menu=None, turn=None,
         turned=False):
    """Its screen: the menu, or rows of text and 3 x 3 cells for a square."""
    seen = (lambda square: 63 - square) if turned else (lambda square: square)
    text, cells, picture, vic = bytearray(b" " * 1000), bytearray(b"\x0c" * 1000), bytearray(8000), bytearray(47)
    vic[0x11] = 0x0B | 0x10 * lit | 0x20 * (menu is None)
    for row, line in enumerate(menu or []):
        text[40 * row:40 * row + len(line)] = line.encode()
    for row, line in ((6, turn or chessxl.TO_MOVE[board.turn]), (8, last), (13, status), (15, depth)):
        for n, letter in enumerate(line):
            at = 8 * (40 * row + 26 + n)
            picture[at:at + 8] = ROM[8 * code(letter):8 * code(letter) + 8]
    for rank in range(8):
        at = 8 * (40 * (1 + 3 * rank) + 0)
        label = str(rank + 1 if turned else 8 - rank)
        picture[at:at + 8] = ROM[8 * code(label):8 * code(label) + 8]
    for square, piece in ((seen(square), piece) for square, piece in board.piece_map().items()):
        at = (7 - square // 8) * 120 + 1 + 3 * (square % 8)
        for n in range(9):
            cell = at + n // 3 * 40 + n % 3
            cells[cell] = 0x1C if piece.color else 0x0C
            picture[8 * cell:8 * cell + 8] = bytes([0x10 + piece.piece_type] * 8)
    for number, square in ((0, cursor), (1, picked)):
        if square is not None:
            vic[0x15] |= 1 << number
            vic[2 * number:2 * number + 2] = frame(seen(square))
    return Look(bytes(text), bytes(cells), bytes(picture), bytes(vic), LETTERS)


class FakeVice:
    """The program as its README and its screen show it, without a C64. replies are its moves; keys whose
    number is in lose do not arrive. todo is what the screen will show at each stop, one by one."""

    replies: list[str] = []
    lose: tuple[int, ...] = ()
    spoil = None                # called with the board after its move is made
    stuck = False               # it never ends a search
    bright = False              # it does not darken the screen
    book: tuple[str, ...] = ()  # moves that come from its book
    says = None                 # instead of what is so
    turned = False              # Black is at the bottom
    slow = 0                    # so many stops from P or M to its search, with the old screen
    between = None              # or with this word
    memory: list[str] = []      # what its menu says of an REU

    def __init__(self):
        self.board, self.level, self.side, self.line = chess.Board(), 2, 0, 0
        self.ponder, self.blank, self.plays, self.closed, self.resting = True, False, None, False, False
        self.screen, self.cursor, self.picked, self.file, self.asked = "menu", chess.E2, None, None, None
        self.time, self.keys, self.stops, self.todo, self.replies = 1000, [], [], [], list(self.replies)
        self.warps, self.watched, self.now, self.last = [], [], None, ""

    # what the driver uses
    def learn(self):
        pass

    def tap(self, *names, hold=0):
        assert not self.resting and len(names) == 1
        name = names[0]
        assert not self.todo and not (self.now and self.now[0] in ("THINKING", "T")), "a key while it thinks"
        self.keys.append(name)
        if len(self.keys) in self.lose:
            return
        getattr(self, "key_in_" + self.screen)(name)

    def key_in_menu(self, name):
        if name == "Down":
            self.line += 1
        elif name == "Return" and self.line == 0:
            self.side = (self.side + 1) % 4
        elif name == "Return" and self.line == 1:
            self.level = (self.level + 1) % len(LEVELS)
        elif name == "Return" and self.line == 2:
            self.ponder = not self.ponder
        elif name == "F1":
            self.screen, self.now = "game", None
        elif name == "e":
            self.screen, self.now = "editor", None
            self.board = chess.Board(self.board.fen())

    def key_in_editor(self, name):
        file, rank = chess.square_file(self.cursor), chess.square_rank(self.cursor)
        if name in ("Left", "Right", "Up", "Down"):
            if self.turned:                         # they go by the screen
                name = {"Left": "Right", "Right": "Left", "Up": "Down", "Down": "Up"}[name]
            file += (name == "Right") - (name == "Left")
            rank += (name == "Up") - (name == "Down")
            self.cursor = chess.square(file % 8, rank % 8)
        elif name == "7":
            self.board.remove_piece_at(self.cursor)
        elif name in "123456":
            was, new = self.board.piece_at(self.cursor), chess.Piece(int(name), chess.WHITE)
            self.board.set_piece_at(self.cursor, chess.Piece(int(name), chess.BLACK) if was == new else new)
        elif name == "t":
            self.board.turn = not self.board.turn
        elif name == "p":
            self.screen, self.last = "game", ""
            self.turned = self.plays == chess.WHITE     # the side that it does not play is at the bottom
            if self.plays == self.board.turn:       # it goes on with the side that it had
                self.think(EDITOR)
                self.todo[:0] = [self.now if self.between is None else (self.between, *self.now[1:])] * self.slow

    def key_in_game(self, name):
        if self.asked:
            if name in "qn":
                self.play(chess.Move(*self.asked, chess.PIECE_SYMBOLS.index(name)))
        elif name == "k":
            self.blank = not self.blank
            self.now = ("BLANK: ANY KEY" if self.blank else "YOUR MOVE", "", True, self.board.copy())
        elif name == "m":
            assert self.plays is None, "M twice"
            self.plays = self.board.turn
            self.think()
            self.todo[:0] = [self.now] * self.slow
        elif name == "Escape":
            self.screen = "menu"
        elif name in "abcdefgh":
            self.file = "abcdefgh".index(name)
        elif name in "12345678" and self.file is not None:
            square, self.file = chess.square(self.file, int(name) - 1), None
            self.cursor, piece = square, self.board.piece_at(square)
            if piece and piece.color == self.board.turn:
                self.picked = None if self.picked == square else square
            elif self.picked is not None:
                move = chess.Move(self.picked, square)
                if chess.Move(self.picked, square, chess.QUEEN) in self.board.legal_moves:
                    self.asked = (self.picked, square)
                    self.now = ("PROMOTE: Q/N", "", True, self.board.copy())
                elif move in self.board.legal_moves:
                    self.play(move)

    # the game
    def play(self, move):
        self.picked = self.asked = self.now = None
        self.last = f"LAST {move.uci()}"
        self.board.push(move)
        if self.plays == self.board.turn and not self.board.is_game_over() and not self.board.is_repetition(3):
            self.think()

    def think(self, shown="BLANK: ANY KEY"):
        before, uci = self.board.copy(), self.replies.pop(0)
        self.now = (shown, "", True, before)
        word = "BOOK MOVE" if uci in self.book else "THINKING"
        self.todo = [(" OUR MOVE", "", True, before), (word[0], "DEPTH 0", True, before)]
        if self.stuck:
            return
        if word == "THINKING":
            self.todo += [None, (word, "DEPTH 4", self.bright, before), (word, " EPTH 4", True, before)]
        self.todo.append((" " + word[1:], "", True, before))
        self.board.push_uci(uci)
        self.last = f"LAST {uci}"
        if self.spoil:
            self.spoil()

    def step(self):
        """To the next stop. After a None the C64 is stopped by the driver itself."""
        self.now = self.todo.pop(0)
        if self.now is None:
            self.now = self.todo.pop(0)
            return False
        self.time += 12 * SECOND if self.now[1].startswith(" ") else 100
        if self.now[0] in ("T", "B"):
            self.began = self.time
        return True

    def run(self):
        if self.todo:
            if self.step():
                self.stops.append((True, self.time))
        elif self.now and self.now[0][:1] == " ":
            self.now = None

    def stop(self, seconds):
        assert self.watched == chessxl.DRAWN
        if self.stops:
            return self.stops.pop(0)
        if self.todo:
            return (True, self.time) if self.step() else None
        self.time += int(max(seconds, 1) * SECOND * 10)
        return None

    def clock(self):
        return self.time

    def warp(self, on):
        self.warps.append(on)

    def watch(self, address):
        self.watched.append(address)

    def rest(self):
        self.resting = True

    def wake(self):
        self.resting = False

    def close(self):
        self.closed = True

    def look(self):
        assert not self.resting
        board = self.board
        if self.screen == "menu":
            return draw(board, menu=[f"     PLAY AS ......  {SIDES[self.side]}", f"     LEVEL ........ {LEVELS[self.level]}",
                                     f"     PONDER .......  {'ON' if self.ponder else 'OFF'}", *self.memory])
        if self.screen == "editor":
            return draw(board, EDITOR, cursor=self.cursor, turned=self.turned)
        if self.now:
            status, depth, lit, board = self.now
            return draw(board, status, depth, self.last, lit, self.cursor, self.picked, turned=self.turned)
        status = self.says or ("CHECKMATE" if board.is_checkmate() else "STALEMATE" if board.is_stalemate() else
                               "DRAW" if board.is_repetition(3) else "YOUR MOVE")
        return draw(board, status, "", self.last, True, self.cursor, self.picked, turned=self.turned)


@pytest.fixture(autouse=True)
def quick(monkeypatch):
    monkeypatch.setattr(ChessXLGame, "hold", 0)
    monkeypatch.setattr(ChessXLGame, "patience", 0.1)


def game(opening="", replies="", level="20", play=ChessXLGame, **settings):
    fake = type("Set", (FakeVice,), {"replies": replies.split(), **settings})
    return play(opening.split(), level, vice=fake)


def test_every_position_is_read_from_the_dots():
    pieces = chessxl.Pieces(draw(chess.Board()))
    for fen in ("r3k2r/8/8/3qQ3/3Qq3/8/8/R3K2R w KQkq - 0 1", "8/8/3k4/8/8/4K3/8/8 w - - 0 1",
                "nbrqkpPN/pppppppp/8/8/8/8/PPPPPPPP/KQRBNNBR w - - 0 1"):
        board = chess.Board(fen)
        assert pieces.read(draw(board)) == board.board_fen()


def test_a_board_that_is_being_drawn_is_no_board():
    look = draw(chess.Board())
    pieces = chessxl.Pieces(look)
    half = bytearray(look.picture)
    half[8 * (6 * 3 * 40 + 1) + 5] ^= 0xFF            # a2
    assert pieces.read(Look(look.text, look.cells, bytes(half), look.vic, LETTERS)) is None
    with pytest.raises(ChessXLFault, match="new game"):
        chessxl.Pieces(draw(chess.Board("8/8/3k4/8/8/4K3/8/8 w - - 0 1")))


def test_the_text_and_the_frames():
    look = draw(chess.Board(), "THINKING", "DEPTH 4", "LAST e2e4", False, chess.H8, chess.A1)
    assert (look.status, look.row(15), look.last, look.lit) == ("THINKING", "DEPTH 4", "LAST e2e4", False)
    assert (look.sprite(0), look.sprite(1)) == (chess.H8, chess.A1) and not look.in_menu
    assert draw(chess.Board()).sprite(1) is None and "THINKING" in str(look)
    menu = draw(chess.Board(), menu=["     LEVEL ........ 10 ( 3 MIN)"])
    assert menu.in_menu and menu.setting("LEVEL") == "10 ( 3 MIN)" and menu.setting("PONDER") == ""
    assert "LEVEL" in str(menu)


def test_every_setting_is_made_and_seen():
    g = game("e2e4 e7e5", level="180")
    assert (SIDES[g.vice.side], LEVELS[g.vice.level], g.vice.ponder, g.vice.blank) == \
        ("HUMANS", "10 ( 3 MIN)", False, True)
    assert g.vice.warps == [False, True] and g.vice.watched == chessxl.DRAWN


WITH_REU = ["      REU  16 MB  262144 ENTRIES", "      BIG BOOK, ENDGAME TABLES"]


def test_the_form_with_an_reu_is_the_same_game_if_it_says_what_it_found():
    g = game("e2e4 e7e5", "g1f3", play=ChessXLReuGame, memory=WITH_REU)
    assert g.reply()[0].uci() == "g1f3"
    for memory in (["      NO REU: 256 ENTRIES"], WITH_REU[:1], ["      REU  512 KB  8192 ENTRIES", WITH_REU[1]]):
        with pytest.raises(ChessXLFault, match="does not say"):
            game(play=ChessXLReuGame, memory=memory)


def test_the_reu_and_its_contents_are_options_of_vice(monkeypatch):
    seen = []
    monkeypatch.setattr(chessxl.Vice, "__init__", lambda self, *more: seen.append(more))
    chessxl.ChessXLGame.new_vice(), chessxl.ChessXLReuGame.new_vice()
    assert seen == [(chessxl.PRG,), (chessxl.REU_PRG, "-reu", "-reusize", "16384", "-reuimage",
                                     str(chessxl.REU_IMAGE), "+reuimagerw")]


@pytest.mark.parametrize("key", ["Down", "Return", "F1", "k"])
def test_a_setting_that_cannot_be_made_is_a_fault(key, monkeypatch):
    tap = FakeVice.tap
    monkeypatch.setattr(FakeVice, "tap", lambda self, *names, hold=0: names[0] == key or tap(self, *names))
    with pytest.raises(ChessXLFault, match="cannot set"):
        game()


def test_it_plays_either_side_after_the_opening():
    g = game("e2e4 e7e5", "g1f3 f1c4")
    move, cycles = g.reply()
    assert (move.uci(), cycles) == ("g1f3", 12 * SECOND + 100)
    g.push("b8c6")
    assert g.reply()[0].uci() == "f1c4" and g.vice.keys.count("m") == 1
    assert g.log[0] == f"move g1f3 cycles {12 * SECOND + 100} depth 4"
    assert game("e2e4", "e7e5").reply()[0].uci() == "e7e5"


def test_our_move_may_come_first():
    g = game("e2e4", "g1f3")
    g.push("e7e5")
    assert g.reply()[0].uci() == "g1f3" and g.vice.board.fen() == g.board.fen()


def test_castling_en_passant_and_the_promotions_that_it_offers():
    g = game("e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 b8c6 f1e2 c8d7 e1g1 g7g6 d6c7 f8g7", "e8g8")
    g.push("c7d8n")
    g.reply()
    assert g.vice.board.fen() == g.board.fen() and g.vice.board.piece_type_at(chess.D8) == chess.KNIGHT
    assert "Escape" not in g.vice.keys
    g = game("a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6", "b7a8q")        # and one of its own
    assert g.reply()[0].uci() == "b7a8q"


@pytest.mark.parametrize("ours,line", [
    ("b7a8r", "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6"),
    ("b7a8b", "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6"),
    ("a2b1r", "h2h3 b7b5 h3h4 b5b4 a2a3 b4a3 b2b3 a3a2 h4h5")])
def test_a_promotion_that_it_does_not_offer_is_set_up_in_its_editor(ours, line):
    white = ours.startswith("b7")
    g = game(line, "h6h5 h5h4" if white else "h5h6 h6g7")
    g.push(ours)
    assert g.reply()[0].uci() == ("h6h5" if white else "h5h6")
    assert g.vice.board.board_fen() == g.board.board_fen() and g.vice.keys.count("m") == 1
    assert g.log[0].startswith("set up ") and g.log[1].startswith("move ")
    g.push("g1f3" if white else "g8f6")
    g.reply()
    assert g.vice.board.board_fen() == g.board.board_fen()


@pytest.mark.parametrize("lost", range(1, 14))
def test_a_lost_key_never_plays_another_move(lost):
    g = game("e2e4 e7e5", "g1f3 f1c4", lose=(len(game().vice.keys) + lost,))
    assert g.reply()[0].uci() == "g1f3"
    g.push("b8c6")
    assert g.reply()[0].uci() == "f1c4" and g.vice.board.fen() == g.board.fen()


@pytest.mark.parametrize("ours,line,replies", [
    ("b7a8r", "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7", "h7h6 h6h5 h5h4"),
    ("a2b1b", "h2h3 b7b5 h3h4 b5b4 a2a3 b4a3 b2b3 a3a2", "h4h5 h5h6 h6g7")])
def test_after_its_editor_it_goes_on_with_the_side_that_it_had(ours, line, replies):
    g = game(line, replies)
    g.reply()
    g.push(ours)
    assert g.reply()[0].uci() == replies.split()[1] and g.vice.keys.count("m") == 1
    g.push("g1f3" if g.board.turn else "g8f6")
    assert g.reply()[0].uci() == replies.split()[2]
    assert g.vice.board.board_fen() == g.board.board_fen()


PROMOTES = "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7", "h7h6 h6h5"


def test_a_slow_start_of_its_search_gets_no_second_key():
    """A key while it thinks makes it move at once."""
    g = game(*PROMOTES, slow=50)
    g.reply()
    g.push("b7a8r")
    assert g.reply()[0].uci() == "h6h5" and [g.vice.keys.count(key) for key in "mp"] == [1, 1]
    assert g.retypes == 0 and not any("again" in line for line in g.log)


def test_a_promotion_inside_an_opening_does_not_make_it_play():
    g = game(PROMOTES[0] + " h7h6 b7a8r h6h5 g1f3", "h5h4")
    assert g.vice.keys.count("m") == 0 and g.reply()[0].uci() == "h5h4" and g.vice.keys.count("m") == 1


def test_a_key_that_has_arrived_is_waited_for():
    g = game(*PROMOTES, slow=190, between="")
    g.reply()
    g.push("b7a8r")
    g.vice.slow, g.patience = 250, 5
    assert g.reply()[0].uci() == "h6h5" and g.vice.keys.count("p") == 1 and g.retypes == 0


@pytest.mark.parametrize("key", ["m", "p"])
def test_a_lost_key_before_its_search_is_typed_again_and_told(key):
    probe = game(*PROMOTES)
    probe.reply()
    probe.push("b7a8r")
    probe.reply()
    g = game(*PROMOTES, slow=50, lose=(probe.vice.keys.index(key) + 1,))
    g.reply()
    g.push("b7a8r")
    assert g.reply()[0].uci() == "h6h5" and g.vice.keys.count(key) == 2 and g.retypes == 1
    assert f"{key} typed again" in g.log and sum(line.endswith("typed again 1") for line in g.log) == 1


def test_a_short_search_with_a_choice_is_told(monkeypatch):
    monkeypatch.setattr(chessxl, "SHORT", 13 * SECOND)
    g = game("e2e4 e7e5", "g1f3")
    g.reply()
    assert g.log[0].endswith(" depth 4 short")


def test_castling_that_the_editor_would_give_back_is_a_fault():
    """After its editor a king and a rook at home may castle, whatever was before."""
    g = game("a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6 h2h3 h8h7 h3h4 h7h8 h1h2", "g7g6")
    g.reply()
    g.push("b7a8r")
    with pytest.raises(ChessXLFault, match="castling"):
        g.reply()


def test_its_board_may_be_turned():
    board = chess.Board("r3k2r/8/8/3qQ3/8/8/8/R3K1NR w KQkq - 0 1")
    look = draw(board, cursor=chess.B7, turned=True)
    assert chessxl.Pieces(draw(chess.Board())).read(look) == board.board_fen() and look.sprite(0) == chess.B7


def test_two_promotions_that_it_does_not_offer_with_the_core_as_black():
    """After the first its board is turned, in the game and in its editor."""
    g = game("b1c3 a7a5 b2b4 a5b4 a2a3 b4a3 c1b2 a3b2 g2g4 h7h5 h2h3 h5g4 d2d3 g4h3 f2f3 h3h2", "a1a2 e2e3 e3e4")
    g.reply()
    g.push("h2g1r")
    assert g.reply()[0].uci() == "e2e3" and g.vice.turned
    g.push("b2b1b")
    assert g.reply()[0].uci() == "e3e4" and sum(line.startswith("set up") for line in g.log) == 2


def test_a_lost_key_is_counted():
    assert not game("e2e4").retypes
    keys = len(game().vice.keys)
    assert all(game("e2e4", lose=(keys + n,)).retypes == 1 for n in (1, 2, 3, 4))


def test_a_key_that_was_typed_again_is_told_with_its_next_search():
    """One key too many would make it move at once, so such a search has to be found again."""
    g = game("e2e4 e7e5", "g1f3 f1c4", lose=(len(game("e2e4 e7e5").vice.keys) + 2,))
    g.reply()
    g.push("b8c6")
    g.reply()
    assert g.log == [f"move {move} cycles {12 * SECOND + 100} depth 4{more}" for move, more in
                     (("g1f3", ""), ("f1c4", " typed again 1"))]


def test_a_move_of_its_book_is_told():
    g = game("e2e4 e7e5", "g1f3 f1c4", book=("g1f3",))
    g.reply()
    assert g.log[0].endswith("depth 0 book")
    g.push("b8c6")
    g.reply()
    assert g.log[1].endswith("depth 4")


def test_a_screen_that_is_not_dark_is_a_fault():
    with pytest.raises(ChessXLFault, match="not dark"):
        game("e2e4 e7e5", "g1f3", bright=True).reply()


def test_a_move_that_its_board_does_not_have_is_a_fault():
    def spoil(self):
        self.board.set_piece_at(chess.A3, chess.Piece.from_symbol("Q"))
    with pytest.raises(ChessXLFault, match="a legal move does not come"):
        game("e2e4 e7e5", "g1f3", spoil=spoil).reply()


def test_a_board_that_is_not_ours_at_the_start_of_its_search_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.board.remove_piece_at(chess.A2)
    with pytest.raises(ChessXLFault, match="not ours"):
        g.reply()


def test_a_hang_is_a_fault_with_the_screen():
    with pytest.raises(ChessXLFault, match="(?s)its move does not come.*ply 2.*DEPTH 0"):
        game("e2e4 e7e5", "g1f3", stuck=True).reply()


def test_the_end_that_it_tells_is_compared():
    g = game("f2f3 e7e5 g2g4", "d8h4")
    assert g.reply()[0].uci() == "d8h4" and g.log[-1].endswith("says CHECKMATE")
    for opening, reply, says in (("f2f3 e7e5 g2g4", "d8h4", "YOUR MOVE"), ("e2e4 e7e5", "g1f3", "DRAW"),
                                 ("e2e4 e7e5", "g1f3", "STALEMATE")):
        g = game(opening, reply)
        g.vice.spoil = lambda: setattr(g.vice, "says", says)
        with pytest.raises(ChessXLFault, match="it says " + says):
            g.reply()
    g = game("g1f3 g8f6 f3g1 f6g8 g1f3 g8f6 f3g1", "f6g8")
    assert g.reply()[0].uci() == "f6g8" and g.log[-1].endswith("says DRAW")


def test_it_ends_a_game_after_254_half_moves(monkeypatch):
    monkeypatch.setattr(chessxl, "MAX_PLIES", 3)
    g = game("e2e4 e7e5", "g1f3")
    g.vice.spoil = lambda: setattr(g.vice, "says", "DRAW")
    assert g.reply()[0].uci() == "g1f3" and g.log[-1].endswith("says DRAW")


def test_a_last_move_on_its_panel_that_is_another_is_a_fault():
    g = game("e2e4 e7e5", "g1f3")
    g.vice.spoil = lambda: setattr(g.vice, "last", "LAST g1h3")
    with pytest.raises(ChessXLFault, match="LAST g1h3 for g1f3"):
        g.reply()


def test_what_it_says_of_the_end_is_logged(monkeypatch):
    monkeypatch.setattr(engines, "require_chessxl", lambda: None)
    monkeypatch.setattr(engines, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(engines, "ChessXLGame", lambda opening, level: game(" ".join(opening), "b8c6 g8f6", level))
    e = engines.make_engine("chessxl:20")
    assert e.max_plies == 254 and "4 (20 SEC)" in e.settings and "book, which cannot be switched off" in e.settings
    played = play_game(Fake("d1h5 b8c6 f1c4 g8f6 h5f7".split()), e, "e2e4 e7e5".split())
    assert (played["result"], played["reason"]) == ("1-0", "checkmate")
    assert played["black_answers"][-1] == "end says CHECKMATE" and len(played["black_costs"]) == 2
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
        engines.make_engine("chessxl:21")
    monkeypatch.setattr(chessxl, "PRG", tmp_path / "none.prg")
    with pytest.raises(ChessXLMissing, match="none.prg"):
        engines.make_engine("chessxl:20")
    (tmp_path / "none.prg").write_bytes(b"another version")
    monkeypatch.setattr(chessxl.c64program, "x64sc", lambda: "x64sc")
    monkeypatch.setattr(chessxl.c64program.shutil, "which", lambda name: name)
    with pytest.raises(ChessXLMissing, match="not version 1.1.2"):
        engines.make_engine("chessxl:20")
    for spec in ("chessxl:21:reu", "chessxl:20:rom", "chessxl:20:", "leo:15:reu"):
        with pytest.raises(ValueError):
            engines.make_engine(spec)
    monkeypatch.setattr(chessxl, "REU_PRG", tmp_path / "reu.prg")
    monkeypatch.setattr(chessxl, "REU_IMAGE", tmp_path / "none.reu")
    (tmp_path / "reu.prg").write_bytes(b"the program")
    monkeypatch.setattr(chessxl, "REU_PRG_SHA256", hashlib.sha256(b"the program").hexdigest())
    with pytest.raises(ChessXLMissing, match="none.reu"):
        engines.make_engine("chessxl:20:reu")
    (tmp_path / "none.reu").write_bytes(b"its data")
    with pytest.raises(ChessXLMissing, match="none.reu is not version 1.1.2"):
        engines.make_engine("chessxl:20:reu")
    monkeypatch.setattr(chessxl, "REU_IMAGE_SHA256", hashlib.sha256(b"its data").hexdigest())
    engine = engines.make_engine("chessxl:20:reu")
    assert engine.play is ChessXLReuGame and engine.max_plies == 254 and "16 MB REU" in engine.settings


def test_the_real_program(monkeypatch):
    """Both colours, castling, a rook that it does not offer, mate, and a display that goes away: two minutes."""
    try:
        chessxl.require_files()
    except ChessXLMissing as missing:
        pytest.skip(str(missing))
    monkeypatch.setattr(ChessXLGame, "hold", 0.04)      # not the fakes'
    monkeypatch.setattr(ChessXLGame, "patience", 20)
    for opening, ours in (("a2a3 h7h6 g1f3 g7g6 g2g3 f8g7 f1g2 g8f6 e1g1", "e8g8"),
                          ("a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 g7g5 h2h4 h7h6 h4g5 e7e6 g5h6 d7d6 h6h7", "")):
        g = ChessXLGame(opening.split(), "10")
        try:
            pids = [p.pid for p in g.vice.processes]
            if not ours:                        # it has played before, and cannot meet both threats
                g.reply()
            g.push(ours or next(m.uci() for m in g.board.legal_moves if m.promotion == chess.ROOK))
            move, cycles = g.reply()
            assert 2_000_000 < cycles < 20 * SECOND and int(re.search(r"depth (\d+)", g.log[-1])[1]) > 2
            assert any(line.startswith("set up") for line in g.log) == (not ours)
            g.push(next(iter(g.board.legal_moves)).uci())
            g.reply()
            assert g.vice.wake() is None and g.pieces.read(g.vice.look()) == g.board.board_fen()
        finally:
            g.close()
        if shutil.which("ps"):
            left = subprocess.run(["ps", "-o", "pid=", "-p", ",".join(map(str, pids))], capture_output=True, text=True)
            assert not left.stdout.split()
    g = ChessXLGame("f2f3 e7e5".split(), "10")
    try:
        g.push("g2g4")
        assert g.reply()[0].uci() == "d8h4" and g.log[-1].endswith("says CHECKMATE")
        g.vice.wake()
        g.vice.processes[0].kill()          # Xvfb; Xlib is not to end this process
        g.vice.processes[0].wait()
        g.vice.tap("a")
        time.sleep(1)
        with pytest.raises((ChessXLFault, OSError)):
            g.vice.look()
    finally:
        g.close()


@pytest.mark.parametrize("play,require,lose", [
    (ChessXLGame, "require_files", False), (ChessXLGame, "require_files", True),
    (ChessXLReuGame, "require_reu_files", False), (ChessXLReuGame, "require_reu_files", True)])
def test_the_real_program_goes_on_after_its_editor(play, require, lose, monkeypatch):
    """The core as Black takes a rook and a bishop: its board is turned after the first, its searches are whole,
    also if a P is lost."""
    try:
        getattr(chessxl, require)()
    except ChessXLMissing as missing:
        pytest.skip(str(missing))
    monkeypatch.setattr(ChessXLGame, "hold", 0.04)      # not the fakes'
    monkeypatch.setattr(ChessXLGame, "patience", 20)
    g = play("b1c3 a7a5 b2b4 a5b4 a2a3 b4a3 c1b2 a3b2 g2g4 h7h5 h2h3 h5g4 d2d3 g4h3 f2f3 h3h2".split(), "10")
    tap, typed = g.vice.tap, []

    def lossy(*names, hold):
        typed.append(names[0])
        if not (lose and names == ("p",) and typed.count("p") == 1):
            tap(*names, hold=hold)
    try:
        g.reply()
        g.vice.tap = lossy
        for piece in (chess.ROOK, chess.BISHOP, None):          # and a move is typed on the turned board
            g.push(next(m.uci() for m in g.board.legal_moves if m.promotion == piece))
            choice = g.board.legal_moves.count() > 1
            cycles = g.reply()[1]
            assert not choice or cycles > 2_000_000 and int(re.search(r"depth (\d+)", g.log[-1])[1]) > 2, g.log
        again = g.log.count("p typed again")            # one may be lost without our help too
        assert typed.count("p") == 2 + again and again >= lose
        g.vice.wake()
        assert g.vice.look().turned and g.pieces.read(g.vice.look()) == g.board.board_fen()
    finally:
        g.close()


def test_the_real_program_with_an_reu(monkeypatch):
    """Its big book after 1.e4 e5, a search, and mate."""
    try:
        chessxl.require_reu_files()
    except ChessXLMissing as missing:
        pytest.skip(str(missing))
    monkeypatch.setattr(ChessXLGame, "hold", 0.04)      # not the fakes'
    monkeypatch.setattr(ChessXLGame, "patience", 20)
    for opening, said in (("e2e4 e7e5", " depth 0 book"), ("f2f3 e7e5 g2g4", " says CHECKMATE"),
                          ("c2c3 g7g6 f2f4 f7f5 a2a4 h7h5", "")):
        g = ChessXLReuGame(opening.split(), "10")
        try:
            cycles = g.reply()[1]
            assert g.log[-1].endswith(said) and (said or 4 * SECOND < cycles < 20 * SECOND)
        finally:
            g.close()
