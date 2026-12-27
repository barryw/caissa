"""Play one game against Chess XL 1.1.2 for the C64 (the form with the network), the released program, in VICE:
ChessXLGame without an REU, ChessXLReuGame with one of 16 MB and the contents that come with the program for it (a
big opening book, endgame tables, a transposition table of 262,144 entries in place of 256).

It is used as a person uses it, see c64program.py. Its menu is a screen of text; its board and panel are a
picture of 320 x 200 dots, with the cursor and the marks as sprites over it; the letters are those of the C64,
the pieces are learned from the board of a new game.
With "PLAY AS HUMANS" it plays neither side, so the opening is entered in its own game, and M lets it play the
side to move from there on. K darkens the screen for as long as it thinks, which makes it faster.

Its book cannot be switched off. It says "BOOK MOVE" where it uses it, and that is in the log.
A pawn of ours can become a queen or a knight there, nothing else. For a rook or a bishop the position is set up
in its editor instead, and it plays on from that: no earlier position can come again after such a move.

Time: from the moment that "THINKING" (or "BOOK MOVE") is drawn to the moment that it is wiped off. VICE stops at
both and tells its cycle counter. Not in it: from our last key to "THINKING" (about 160,000 cycles) and the
drawing of its move (about 60,000). The clock runs on while a transfer of the REU stops the CPU.

The program is not in the repository: core/build/chessxl/chess64_no_REU.prg or CHESSXL=PATH, and
core/build/chessxl-reu/chess64_REU.prg or CHESSXL_REU=PATH with chessxl_REU_16MB.reu beside it.
"""
from __future__ import annotations

import os
import re
import time
from dataclasses import dataclass
from pathlib import Path

import chess

import c64program
from c64program import CPU_HZ, START, ProgramGame
from c64program import ProgramFault as ChessXLFault
from c64program import ProgramMissing as ChessXLMissing
from leo import LETTERS, alphabet

BUILD = Path(__file__).resolve().parents[1] / "build"
PRG = Path(os.environ.get("CHESSXL") or BUILD / "chessxl/chess64_no_REU.prg")
PRG_SHA256 = "fc1dc4f2efba410bb71f4e062825d994bdc3b64da2041a01a268d8895ec25737"
REU_PRG = Path(os.environ.get("CHESSXL_REU") or BUILD / "chessxl-reu/chess64_REU.prg")
REU_PRG_SHA256 = "82c18f079674372049b1585a7aeb6c48ca4f6dc3c3fd19a83fec5f51c21bc85a"
REU_IMAGE = REU_PRG.with_name("chessxl_REU_16MB.reu")
REU_IMAGE_SHA256 = "33b4e1a86478d140d143f7bda6d59e467af7cf59a37263fc312b55399ffc1be6"
# What its menu says of a level, by the seconds that it names, and the seconds of the C64 after which a search
# counts as hung.
LEVELS = {name: (said, 10 * int(name) + 300) for name, said in (
    ("10", "3 (10 SEC)"), ("20", "4 (20 SEC)"), ("30", "5 (30 SEC)"),
    ("120", "9 ( 2 MIN)"), ("180", "10 ( 3 MIN)"), ("300", "11 ( 5 MIN)"))}
MENU, CELLS, PICTURE, VIC = 0xC000, 0xD000, 0xE000, 0xD000   # the text, the colours, the dots (under the I/O)
PANEL = 26                              # its first column
TURN, LAST, STATUS, DEPTH = 6, 8, 13, 15        # rows
DRAWN = [PICTURE + row * 320 + PANEL * 8 for row in (STATUS, DEPTH)]    # written last in a letter
SHORT = 400_000                         # cycles: a search with a choice of moves that is under it is told
MAX_PLIES = 254                         # then it says DRAW, whatever the position
EDITOR = "1-6=PNBRQK"
OVER = ("CHECKMATE", "STALEMATE", "DRAW")
TO_MOVE = {chess.WHITE: "WHITE TO MOVE", chess.BLACK: "BLACK TO MOVE"}
WHITE_INK = 1


def require_files() -> None:
    c64program.require_files("Chess XL", "1.1.2", PRG, PRG_SHA256)


def require_reu_files() -> None:
    c64program.require_files("Chess XL", "1.1.2", REU_PRG, REU_PRG_SHA256)
    c64program.require_files("Chess XL", "1.1.2", REU_IMAGE, REU_IMAGE_SHA256)


@dataclass
class Look:
    """What a person sees at one moment."""
    text: bytes         # the menu, 25 rows of 40 screen codes
    cells: bytes        # the board and the panel: colour of the dots and of the ground, 25 rows of 40
    picture: bytes      # the dots of each cell, 8 bytes
    vic: bytes          # the registers of the screen and of the sprites
    letters: dict[bytes, str]

    def row(self, row: int, first: int = PANEL) -> str:
        return "".join(self.letters.get(self.picture[at:at + 8], ".")
                       for at in range(320 * row + 8 * first, 320 * row + 320, 8)).rstrip()

    @property
    def in_menu(self) -> bool:
        return not self.vic[0x11] & 0x20

    @property
    def lit(self) -> bool:
        return bool(self.vic[0x11] & 0x10)

    @property
    def status(self) -> str:
        return self.row(STATUS)

    @property
    def last(self) -> str:
        return self.row(LAST)

    @property
    def turned(self) -> bool:
        """Black is at the bottom: so after its editor, if it plays White."""
        return self.row(1, 0)[:1] == "1"

    def setting(self, name: str) -> str:
        found = re.search(rf" {name} \.+ (.{{12}})", "".join(map(letter, self.text))) if self.in_menu else None
        return found[1].strip() if found else ""

    def sprite(self, number: int) -> int | None:
        """The square that a frame is on. 0 is the cursor, 1 the piece that has been picked up."""
        x, y = self.vic[2 * number], self.vic[2 * number + 1]
        if not self.vic[0x15] >> number & 1:
            return None
        (file, dx), (rank, dy) = divmod(x - 0x20, 24), divmod(0xDA - y, 24)
        if dx or dy or not 0 <= file < 8 or not 0 <= rank < 8:
            return None
        return chess.square(file, rank) ^ 63 * self.turned

    def glyphs(self) -> dict[int, tuple[bytes, int]]:
        """For each square its dots, and the colour of those."""
        found, turned = {}, self.turned
        for square in chess.SQUARES:
            seen = square ^ 63 * turned
            at = (7 - chess.square_rank(seen)) * 120 + 1 + 3 * chess.square_file(seen)
            found[square] = (b"".join(self.picture[8 * (at + n):8 * (at + n) + 24] for n in (0, 40, 80)),
                             self.cells[at + 41] >> 4)
        return found

    def __str__(self) -> str:
        """The menu, or the panel and the pieces as they are drawn: a dot is a cell with some."""
        if self.in_menu:
            text = "".join(map(letter, self.text))
            return "\n".join(text[n:n + 40] for n in range(0, 1000, 40))
        return "\n".join(self.row(n, 0) for n in range(25))


def letter(code: int) -> str:
    code &= 0x7F
    return chr(code) if 32 <= code < 64 or 64 < code < 91 else "."


class Pieces:
    """Its drawings, learned from the board of a new game: one for each piece, in the colour of its side."""

    def __init__(self, look: Look) -> None:
        board = chess.Board()
        self.types = {shape: board.piece_type_at(square) for square, (shape, _) in look.glyphs().items()}
        if len(self.types) != 7 or self.read(look) != START:
            raise ChessXLFault("this is not the board of a new game\n" + str(look))

    def at(self, look: Look, square: int) -> chess.Piece | None:
        shape, ink = look.glyphs()[square]
        return chess.Piece(self.types[shape], ink == WHITE_INK) if self.types.get(shape) else None

    def read(self, look: Look) -> str | None:
        """The board as in a FEN, or None while it is being drawn."""
        board = chess.BaseBoard.empty()
        for square, (shape, ink) in look.glyphs().items():
            if shape not in self.types:
                return None
            if self.types[shape]:
                board.set_piece_at(square, chess.Piece(self.types[shape], ink == WHITE_INK))
        return board.board_fen()


class Vice(c64program.Vice):
    def learn(self) -> None:
        self.quiet("bank rom")
        self.letters = alphabet(self.memory(LETTERS, 1024))

    def look(self) -> Look:
        """The C64 stands still after it."""
        self.quiet("bank io")
        vic = self.memory(VIC, 0x2F)
        self.quiet("bank ram")          # the colours and the dots are under the I/O and the KERNAL
        data = self.block(MENU, 0xFFFF)
        text, cells, picture = (data[at - MENU:][:count] for at, count in
                                ((MENU, 1000), (CELLS, 1000), (PICTURE, 8000)))
        return Look(text, cells, picture, vic, self.letters)


class ChessXLGame(ProgramGame):
    hold = 0.04
    playing = False         # it has a side
    memory: tuple[str, ...] = ()        # what its menu has to say that it found

    def __init__(self, opening: list[str], level: str = "20", vice=None) -> None:
        self.level, self.budget = LEVELS[level][0], LEVELS[level][1] * CPU_HZ
        super().__init__(opening, vice or self.new_vice)

    @staticmethod
    def new_vice() -> Vice:
        return Vice(PRG)

    def _set_up(self) -> None:
        self.vice.learn()
        self._wait("the program", lambda look: look.setting("LEVEL"), 60)
        if not self._sees(lambda look: all(f" {found} " in str(look) for found in self.memory), 40):
            self._fail(f"it does not say {self.memory}")
        wanted = {"PLAY AS": "HUMANS", "LEVEL": self.level, "PONDER": "OFF"}
        for number, (name, value) in enumerate(wanted.items()):
            if number:
                self.vice.tap("Down", hold=self.hold)
            self._press(f"{name} {value}", lambda look: look.setting(name) == value, "Return")
        look = self.vice.look()
        if any(look.setting(name) != value for name, value in wanted.items()):
            self._fail("the settings are not as they were set", look)
        self._press("a new game", lambda look: not look.in_menu and look.status == "YOUR MOVE", "F1")
        self.pieces = Pieces(self.vice.look())
        self._press("the screen dark", lambda look: look.status == "BLANK: ANY KEY", "k")
        for address in DRAWN:
            self.vice.watch(address)

    @staticmethod
    def _begun(look: Look) -> bool:
        """It thinks, or has a move from its book. Both words may still be half drawn."""
        return look.status[:1] == "T" or look.status[:1] == "B" and look.status != "BLANK: ANY KEY"

    def _state(self, look: Look, move: chess.Move, after: chess.Board) -> str:
        if self._begun(look) or self.pieces.read(look) == after.board_fen():
            return "done"
        if look.status == "PROMOTE: Q/N":
            return "asked"
        if look.row(TURN) != TO_MOVE[not after.turn] or look.status not in ("YOUR MOVE", "BLANK: ANY KEY"):
            return "busy"                       # no key now: while it thinks one makes it move at once
        return "picked" if look.sprite(1) == move.from_square else "free"

    def _type(self, move: chess.Move, after: chess.Board) -> None:
        """A move is made with its fourth key, so the first square is seen before the second is typed. A digit
        whose letter was lost does nothing."""
        if move.promotion in (chess.ROOK, chess.BISHOP):
            return self._edit(move, after)
        name, tries = move.uci(), 0
        keys = {"free": name[:2], "picked": name[2:4], "asked": name[4:], "busy": ""}
        while (state := self._state(self.vice.look(), move, after)) != "done":
            if tries == 12:
                self._fail(f"{name} is not accepted")
            for key in keys[state]:
                self.vice.tap(key, hold=self.hold * (1 + tries))
            if not self._sees(lambda look: self._state(look, move, after) not in (state, "busy"), 30):
                tries += 1
                self.retypes += state != "busy"

    def _sees(self, true, times: int = 5) -> bool:
        for _ in range(times):
            if true(self.vice.look()):
                return True
            self.vice.run()
            time.sleep(self.hold / 2)
        return False

    def _edit(self, move: chess.Move, after: chess.Board) -> None:
        """The position after the move, set up in its editor."""
        self._press("its menu", lambda look: look.in_menu, "Escape")
        self._press("its editor", lambda look: not look.in_menu and look.status == EDITOR, "e")
        for square, key in ((move.from_square, "7"), (move.to_square, str(move.promotion))):
            for way, there in ((("Left", "Right"), chess.square_file), (("Down", "Up"), chess.square_rank)):
                for _ in range(20):
                    look = self._wait("its cursor", lambda look: look.sprite(0) is not None)
                    if not (off := there(square) - there(look.sprite(0))):
                        break
                    at = look.sprite(0)
                    self.vice.tap(way[(off > 0) != look.turned], hold=self.hold)
                    self._sees(lambda look: look.sprite(0) not in (None, at))
            piece = after.piece_at(square)
            self._press(f"{piece} on {chess.square_name(square)}", lambda look: look.sprite(0) == square
                        and self.pieces.at(look, square) == piece, key)
        if self.vice.look().row(TURN) != TO_MOVE[after.turn]:
            self._once("t", lambda look: look.row(TURN) == TO_MOVE[after.turn], EDITOR)
        look = self.vice.look()
        if self.pieces.read(look) != after.board_fen() or look.row(TURN) != TO_MOVE[after.turn]:
            self._fail("the position is not as it was set up", look)
        placed = chess.Board(after.fen())       # what may castle by the places alone, as after its editor
        placed.castling_rights = chess.BB_CORNERS
        if placed.clean_castling_rights() != after.castling_rights:
            self._fail("its editor gives back a right of castling", look)
        self.log.append(f"set up {after.fen()}")
        # If it plays, it goes on with the side that it had.
        self._once("p", self._begun if self.playing else lambda look: look.status == "YOUR MOVE", EDITOR)

    def _start(self) -> None:
        """It plays the side to move. Not twice: that would give the side back."""
        self._once("m", self._begun, "YOUR MOVE", "BLANK: ANY KEY")
        self.playing = True

    def _once(self, key: str, true, *before: str) -> None:
        """A key after which it may think, when one more would make it move at once. It is typed again only if,
        after a long time, one of the words that stood there before it still does. A look goes on by one stop of
        VICE at the most, and they are up to 10 from the key to the search. A key is lost now and then, when VICE
        stands at such a stop while it is down."""
        for _ in range(10):
            self.vice.tap(key, hold=self.hold)
            if self._sees(true, 200):
                return
            if self.vice.look().status not in before:       # it has arrived
                self._wait(f"what {key} is for", true)
                return
            self.retypes += 1
            self.log.append(f"{key} typed again")
        self._fail(f"{key} does nothing")

    def _drawn(self, what: str, true, began: int | None = None) -> tuple[int, Look]:
        """The clock when a letter that is watched has been drawn and true(look), and that look."""
        limit = time.monotonic() + self.patience
        while True:
            stop = self.vice.stop(5 if began is None or self.dark else 0.02)
            while self.vice.stops:              # the C64 stands at the last one
                stop = self.vice.stop(0)
            if not stop:
                self.vice.clock()               # stops it
            look = self.vice.look()
            if stop and true(look):
                return stop[1], look
            if found := re.search(r"EPTH +(\d+)", look.row(DEPTH)):
                self.depth = int(found[1])
            self.dark = self.dark or not look.lit
            if self.vice.clock() - began > self.budget if began else time.monotonic() > limit:
                self._fail(f"{what} does not come", look)

    def reply(self) -> tuple[chess.Move, int]:
        """Its move (also pushed on self.board) and the cycles it thought."""
        before = self.retypes
        if self._hand_over():
            self._start()
        self.depth, self.dark = 0, False
        began, look = self._drawn("its search", self._begun)
        if self.pieces.read(look) != self.board.board_fen():
            self._fail("its board is not ours", look)
        book = look.status[:1] == "B"
        ended, look = self._drawn("its move", lambda look: not self._begun(look), began)
        cycles, choice = ended - began, self.board.legal_moves.count() > 1
        if not (self.dark or book) and cycles > CPU_HZ:
            self._fail("its screen was not dark", look)
        move, look = self._their_move(lambda look, moved: look.status == "YOUR MOVE" or look.status.startswith(OVER))
        self.log.append(f"move {move.uci()} cycles {cycles} depth {self.depth}" + " book" * book
                        + " short" * (choice and not book and cycles < SHORT)
                        + f" typed again {self.retypes - before}" * (self.retypes > before)
                        + ("" if look.status == "YOUR MOVE" else f" says {look.status}"))
        self._agree(move, look)
        self.vice.rest()
        return move, cycles

    def _agree(self, move: chess.Move, look: Look) -> None:
        """What it says of its move and of the end is so. A draw that it does not see is no fault."""
        board, says = self.board, look.status
        drawn = (board.is_repetition(3) or board.is_fifty_moves() or board.is_insufficient_material()
                 or len(board.move_stack) >= MAX_PLIES)
        if look.last != f"LAST {move.uci()}" or says.startswith("CHECKMATE") != board.is_checkmate() \
                or says.startswith("STALEMATE") != board.is_stalemate() or says.startswith("DRAW") and not drawn:
            self._fail(f"it says {says}, {look.last} for {move.uci()}", look)

    def end(self, uci: str) -> None:
        """Our last move, only to see what it says of the end of the game: a fault is logged."""
        self.board.push_uci(uci)
        try:
            self.vice.wake()
            self._type(self.board.peek(), self.board)
            self._sees(lambda look: look.status.startswith(OVER) or self._begun(look), 20)
            look = self.vice.look()
            self.log.append(f"end says {'nothing, it thinks' if self._begun(look) else look.status}")
        except (ChessXLFault, OSError) as fault:
            self.log.append(f"end fault: {fault}")


class ChessXLReuGame(ChessXLGame):
    memory = ("REU  16 MB  262144 ENTRIES", "BIG BOOK, ENDGAME TABLES")

    @staticmethod
    def new_vice() -> Vice:
        return Vice(REU_PRG, "-reu", "-reusize", "16384", "-reuimage", str(REU_IMAGE), "+reuimagerw")
