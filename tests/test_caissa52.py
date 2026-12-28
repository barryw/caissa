"""The driver of Caissa 5.2, tools/match/caissa52.py, against its screen as it was seen, and against the program if
it is there."""
import shutil
import sys
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import c64program  # noqa: E402
import caissa52  # noqa: E402
import engines  # noqa: E402
from c64program import ProgramFault, ProgramMissing  # noqa: E402
from caissa52 import Caissa52Game, Look, Pieces  # noqa: E402

SECOND = caissa52.CPU_HZ


def draw(board, white_below=True, prompt=">", line="", number=1):
    """Its screen: 4 x 3 characters for a square, and the characters of a piece are those of its place."""
    screen = bytearray(b" " * 1000)
    for square in range(64):
        down, right = divmod(square, 8)
        rank, file = (7 - down, right) if white_below else (down, 7 - right)
        at, ground = 120 * down + 1 + 4 * right, 0x20 if (down + right) % 2 else 0x40
        for n in range(12):
            screen[at + n // 4 * 40 + n % 4] = ground
        if piece := board.piece_at(chess.square(file, rank)):
            royal = {chess.QUEEN: 0x59, chess.KING: 0x5F} if white_below else {chess.KING: 0x59, chess.QUEEN: 0x5F}
            code = {chess.PAWN: 0x41, chess.KNIGHT: 0x47, chess.BISHOP: 0x4D, chess.ROOK: 0x53, **royal}[piece.piece_type]
            for n in range(6):
                screen[at + 1 + n // 2 * 40 + n % 2] = code + n | (0x80 if piece.color != white_below else 0)
        screen[40 * (1 + 3 * down)] = 0x31 + rank
        screen[40 * 24 + 2 + 4 * right] = 1 + file
    for row, column, text in ((22, 33, prompt + line), (24, 33, f"ZUG:{number:3}")):
        for n, letter in enumerate(text):
            screen[40 * row + column + n] = ord(letter) & 0x3F
    return Look(bytes(screen))


class FakeVice:
    """The program as its screen shows it. replies are its moves; keys whose number is in lose do not arrive."""

    replies: list[str] = []
    lose: tuple[int, ...] = ()

    def __init__(self):
        self.board, self.mine, self.prompt, self.line = chess.Board(), chess.WHITE, ":", ""
        self.keys, self.time, self.limit, self.closed = [], 1000, b"0:03:00", False
        self.replies, self.warps = list(self.replies), []

    def look(self):
        return draw(self.board, self.mine == chess.BLACK, self.prompt, self.line)

    def tap(self, key, hold=0):
        self.keys.append(key)
        if len(self.keys) in self.lose:
            return
        if self.line == "FEHLER":
            self.line = ""
        if key == "BackSpace":
            self.line = self.line[:-1]
        elif key != "Return":
            self.line = (self.line + {"space": " ", "semicolon": ";"}.get(key, key.upper()))[:6]
        else:
            line, self.line = self.line, ""
            self.enter(line)

    def enter(self, line):
        if line == "N":
            self.board, self.mine = chess.Board(), not self.mine
            self.prompt = ">" if self.mine == chess.BLACK else ":"
        elif line[:1] == "Z":
            self.limit = f"{line[1]}:{line[2:4]}:{line[4:]}".encode()
        elif line == "P":
            self.play()
        else:
            piece = {"D": "q", "T": "r", "L": "b", "S": "n"}.get(line[4:5], "")
            move = chess.Move.from_uci(line[:4].lower() + piece)
            if move not in self.board.legal_moves:
                self.line = "FEHLER"
                return
            self.board.push(move)
            if line[5:] != ";":
                self.play()

    def play(self):
        self.time += 30 * SECOND
        if self.replies:
            self.board.push_uci(self.replies.pop(0))
            self.prompt = ">"

    def memory(self, address, count):
        assert (address, count) == (caissa52.LIMIT, 7)
        return self.limit

    def clock(self):
        return self.time

    def warp(self, on):
        self.warps.append(on)

    def run(self):
        pass

    rest = wake = run

    def close(self):
        self.closed = True


@pytest.fixture(autouse=True)
def quick(monkeypatch):
    monkeypatch.setattr("c64program.time.sleep", lambda seconds: None)
    monkeypatch.setattr(Caissa52Game, "patience", 0.2)


def vice(**more):
    return type("Vice", (FakeVice,), more)


@pytest.mark.parametrize("fen", [chess.STARTING_FEN, "r1bqkb1r/pppp1Qpp/2n2n2/4p3/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 0 4",
                                 "8/2k5/8/3QK3/8/8/1p6/8 w - - 0 1"])
def test_its_board_is_read_from_both_sides(fen):
    board = chess.Board(fen)
    assert Pieces.read(draw(board)) == Pieces.read(draw(board, white_below=False)) == board.board_fen()


def test_a_board_that_is_being_drawn_is_none():
    look = draw(chess.Board())
    for at in (40, 24 * 40 + 2, 2):         # a rank, a file, a piece
        screen = bytearray(look.screen)
        screen[at] = 0x3F
        assert Pieces.read(Look(bytes(screen))) is None


def test_the_opening_is_made_without_replies_and_then_it_plays_either_side():
    game = Caissa52Game(["e2e4", "e7e5"], vice=vice(replies=["g1f3", "f1c4"]))
    assert game.vice.limit == b"0:00:30" and game.vice.board.fen() == game.board.fen()
    move, cost = game.reply()
    assert (move.uci(), cost) == ("g1f3", 30 * SECOND)
    game.push("b8c6")
    assert game.reply()[0].uci() == "f1c4" and game.vice.board.fen() == game.board.fen()

    game = Caissa52Game(["e2e4"], vice=vice(replies=["e7e5"]))
    assert game.reply()[0].uci() == "e7e5"


@pytest.mark.parametrize("piece, key", [("q", "D"), ("r", "T"), ("b", "L"), ("n", "S")])
def test_a_promotion_has_the_german_letter(piece, key):
    line = "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 h7h6".split()
    game = Caissa52Game(line, vice=vice(replies=["e7e6"]))
    game.push("b7a8" + piece)
    assert game.reply()[0].uci() == "e7e6"
    assert [*"b7a8", key.lower(), "semicolon", "Return"] == game.vice.keys[-9:-2] and game.vice.board.fen() == game.board.fen()


def test_a_key_that_is_lost_is_typed_again():
    sound = Caissa52Game(["e2e4", "e7e5"], vice=vice(replies=["g1f3"]))
    for lost in range(1, len(sound.vice.keys) + 1):
        game = Caissa52Game(["e2e4", "e7e5"], vice=vice(replies=["g1f3"], lose=(lost,)))
        assert game.vice.limit == b"0:00:30"
        assert game.reply()[0].uci() == "g1f3" and game.vice.board.fen() == game.board.fen(), lost


def test_typing_is_not_in_warp_and_its_search_is():
    game = Caissa52Game(["e2e4"], vice=vice(replies=["e7e5"]))
    game.vice.warps.clear()
    game.reply()
    assert game.vice.warps == [False, True]


def test_no_move_is_a_fault_with_its_screen():
    game = Caissa52Game(["e2e4"], vice=vice())
    game.budget = SECOND // 10
    with pytest.raises(ProgramFault, match="(?s)a legal move does not come.*ZUG"):
        game.reply()


@pytest.mark.parametrize("lost", [0, 1, 2])
def test_a_line_that_the_monitor_loses_is_sent_once_more(monkeypatch, lost):
    """Only with again, and a second loss is a fault."""
    monitor, sent = c64program.Vice.__new__(c64program.Vice), []
    monitor.socket = type("Socket", (), {"sendall": lambda self, line: sent.append(line)})()
    monitor.buffer = b""
    monitor._take_stops = lambda: None

    def receive(done, seconds):
        monitor.buffer = b"Saving file x\n(C:$e5cf) " if len(sent) > lost else b""
        return bool(done(monitor.buffer))
    monitor._receive = receive
    if lost < 2:
        assert "Saving" in monitor.command("bsave", "Saving file.*\n", again=5) and len(sent) == lost + 1
    else:
        with pytest.raises(ProgramFault, match="no answer to 'bsave'"):
            monitor.command("bsave", "Saving file.*\n", again=5)
        assert len(sent) == 2
    sent.clear()
    if lost:
        with pytest.raises(ProgramFault):
            monitor.command("bsave", "Saving file.*\n")
        assert len(sent) == 1


def test_a_match_needs_the_program(monkeypatch, tmp_path):
    monkeypatch.setattr(caissa52, "D64", tmp_path / "none.d64")
    with pytest.raises(ProgramMissing, match="none.d64"):
        engines.make_engine("caissa52:30")
    with pytest.raises(ValueError, match="no such level"):
        monkeypatch.setattr(engines, "require_caissa52", lambda: None)
        engines.make_engine("caissa52:31")


@pytest.mark.skipif(not (caissa52.D64.is_file() and caissa52.c64program.x64sc() and shutil.which("Xvfb")),
                    reason="needs the program, VICE and Xvfb")
def test_the_program(monkeypatch):
    monkeypatch.undo()
    game = Caissa52Game("e2e4 e7e5 g1f3 b8c6 f1c4 g8f6".split())
    try:
        game.push("e1g1")
        move, cost = game.reply()
        assert 20 * SECOND < cost < 45 * SECOND and game.pieces.read(game.vice.look()) == game.board.board_fen()
    finally:
        game.close()
