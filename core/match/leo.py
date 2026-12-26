"""Play one game against CalcSim Chess C64 2026.9 (engine LEO VIII.1 NN8), the released program, in VICE.

It is used as a person uses it, see c64program.py. Its board and panel are a picture of 320 x 200 dots,
its input line a row of sprites under it; the letters are those of the C64, the pieces are learned from
the board of a new game.
Its side is not fixed: after "-" it waits for the moves of both sides, so the opening is entered in its
own game, and F1 lets it play the side to move from there on, with its clocks at 0.

Time: from the moment that the panel is drawn with "Thinking" to the moment that it is drawn without.
VICE stops at each drawing and tells its cycle counter. The showing of its move is in it (about 80,000
cycles), the way from our RETURN to "Thinking" is not (about 230,000). It cannot switch its screen off:
the VIC takes its cycles while it thinks, and they count.

The program is not in the repository: core/build/leo/calcsim-chess-c64-2026.9.prg or LEO=PATH.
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
from c64program import ProgramFault as LeoFault
from c64program import ProgramMissing as LeoMissing

PRG = Path(os.environ.get("LEO") or
           Path(__file__).resolve().parents[1] / "build/leo/calcsim-chess-c64-2026.9.prg")
PRG_SHA256 = "3c124f51cf1573cbaf7d160dc1abf7c180f81e11c08a9d4807281bc28db04ed3"
# What the panel says of a level, and the seconds of the C64 after which a search counts as hung.
LEVELS = {"15": ("15 s a move", 300), "tournament": ("40/2h, 20/1h", 7200)}
CELLS, INPUT, PICTURE = 0xC000, 0xC900, 0xE000      # the colours, the sprites of the input line, the dots
LETTERS = 0xD800                        # small and capital ones, in the character ROM
PANEL, STATUS = 26, 17                  # its first column, and the row that says what goes on
CLOCKS = {chess.BLACK: 1, chess.WHITE: 18}      # rows
DRAWN = PICTURE + STATUS * 320 + (PANEL - 1) * 8    # the frame beside the status, drawn after it
WHITE_INK = 1


def require_files() -> None:
    c64program.require_files("LEO", "2026.9", PRG, PRG_SHA256)


def alphabet(rom: bytes) -> dict[bytes, str]:
    letters = {}
    for code in range(128):
        letters.setdefault(rom[8 * code:8 * code + 8], chr(code + 96) if 0 < code < 27 else "_" if code == 100
                           else chr(code) if 32 <= code < 96 else ".")
    return letters


@dataclass
class Look:
    """What a person sees at one moment."""
    cells: bytes        # 25 rows of 40: colour of the dots and of the ground
    picture: bytes      # the dots of each cell, 8 bytes
    sprites: bytes      # 8 of 3 letters each
    letters: dict[bytes, str]

    def row(self, row: int, first: int = 0) -> str:
        return "".join(self.letters.get(self.picture[at:at + 8], ".")
                       for at in range(320 * row + 8 * first, 320 * row + 320, 8))

    @property
    def status(self) -> str:
        return self.row(STATUS, PANEL).strip()

    @property
    def line(self) -> str:
        """The input line: whose move it is, or what has been typed."""
        return "".join(self.letters.get(self.sprites[64 * (n // 3) + n % 3:][:24:3], ".") for n in range(24)).strip()

    def glyphs(self) -> dict[int, tuple[bytes, int]]:
        """For each square 5 of its 9 cells, and the colours of the middle one. The corners are left out:
        there it marks the last move."""
        found = {}
        for square in chess.SQUARES:
            at = (7 - chess.square_rank(square)) * 120 + 1 + 3 * chess.square_file(square)
            found[square] = (b"".join(self.picture[8 * (at + n):8 * (at + n) + 8] for n in (1, 40, 41, 42, 81)),
                             self.cells[at + 41])
        return found

    def time(self, colour: chess.Color) -> str:
        """What its clock of that side shows."""
        return self.row(CLOCKS[colour], PANEL)[3:8]

    def clock(self, colour: chess.Color) -> int | None:
        """That in seconds. None from 100 minutes on: it has two digits for the minutes, and shows the
        characters after "9" for the first. The clock is only recorded, so that spoils no game."""
        found = re.fullmatch(r"(\d\d):(\d\d)", self.time(colour))
        return int(found[1]) * 60 + int(found[2]) if found else None

    def __str__(self) -> str:
        """The panel, the input line, and the pieces as they are drawn: # is a cell with dots."""
        return "\n".join([*(self.row(n) for n in range(25)), self.line])


class Pieces:
    """Its drawings, learned from the board of a new game. A piece is a full shape in the colour of its
    side, but a white one on a light square is an outline in black."""

    def __init__(self, look: Look) -> None:
        board, glyphs = chess.Board(), look.glyphs()
        black, white = (chess.SquareSet(board.occupied_co[side]) for side in (chess.BLACK, chess.WHITE))
        self.full = {glyphs[square][0]: board.piece_type_at(square) for square in black}
        self.outline = {glyphs[square][0]: board.piece_type_at(square) for square in white & chess.BB_LIGHT_SQUARES}
        if len(self.full) != 6 or len(self.outline) != 5 or self.full.keys() & self.outline.keys() \
                or self.read(look) != START:
            raise LeoFault("this is not the board of a new game\n" + str(look))

    def read(self, look: Look) -> str | None:
        """The board as in a FEN, or None while it is being drawn."""
        board, unknown = chess.BaseBoard.empty(), []
        for square, (shape, colours) in look.glyphs().items():
            if not any(shape):
                continue
            white = colours >> 4 == WHITE_INK
            if shape in self.full:
                board.set_piece_at(square, chess.Piece(self.full[shape], white))
            elif shape in self.outline and not white:
                board.set_piece_at(square, chess.Piece(self.outline[shape], chess.WHITE))
            else:
                unknown.append(square)
        # The white king begins on a dark square, so his outline is the one that is not learned.
        if len(unknown) == 1 and chess.BB_SQUARES[unknown[0]] & chess.BB_LIGHT_SQUARES \
                and board.king(chess.WHITE) is None:
            board.set_piece_at(unknown.pop(), chess.Piece(chess.KING, chess.WHITE))
        return None if unknown else board.board_fen()


class Vice(c64program.Vice):
    def learn(self) -> None:
        """The letters, and from now on the monitor shows the RAM: the picture is under the KERNAL."""
        self.quiet("bank rom")
        self.letters = alphabet(self.memory(LETTERS, 1024))
        self.quiet("bank ram")

    def look(self) -> Look:
        """The C64 stands still after it."""
        data = self.block(CELLS, 0xFFFF)
        cells, sprites, picture = (data[at - CELLS:][:count] for at, count in
                                   ((CELLS, 1000), (INPUT, 512), (PICTURE, 8000)))
        return Look(cells, picture, sprites, self.letters)


class LeoGame(ProgramGame):
    hold = 0.06             # at half of it some keys are lost

    def __init__(self, opening: list[str], level: str = "15", vice=lambda: Vice(PRG)) -> None:
        self.level, self.budget = LEVELS[level][0], LEVELS[level][1] * CPU_HZ
        super().__init__(opening, vice)

    def _set_up(self) -> None:
        self.vice.learn()
        look = self._wait("the program", lambda look: look.status == "Your move  pon", 60)
        self.pieces = Pieces(look)
        self.vice.warp(False)               # what it says of a setting stands for some seconds only
        for said, *keys in (("book off", "Shift_L", "F1"), ("sound off", "m"), (self.level, "F5")):
            self._press(said, lambda look: look.status == said, *keys)
            for _ in range(5):              # and no second key comes late
                self.vice.run()
                time.sleep(self.hold)
            if (look := self.vice.look()).status != said:
                self._fail(f"{said} does not stay", look)
        self._press("pondering off", lambda look: look.status == "Your move", "p")
        self.vice.tap("minus", hold=self.hold)
        self._wait("the board", lambda look: look.status == "Your move" and look.line == "White to move"
                   and self.pieces.read(look) == START)

    def _type(self, move: chess.Move, after: chess.Board) -> None:
        """RETURN is not pressed before the move stands on the input line."""
        name = move.uci()
        for attempt in range(8):
            hold = self.hold * (1 + attempt)
            if attempt and self.pieces.read(self.vice.look()) == after.board_fen():
                return                  # it was accepted, only late
            for key in name:
                self.vice.tap(key, hold=hold)
            if self._sees(lambda look: look.line == name + "_"):
                self.vice.tap("Return", hold=hold)
                if self._sees(lambda look: self.pieces.read(look) == after.board_fen(), 20):
                    return
            self.retypes += 1
            for _ in range(24):
                if self._sees(lambda look: look.line.endswith("to move"), 1):
                    break
                self.vice.tap("BackSpace", hold=hold)
        self._fail(f"{name} is not accepted")

    def _sees(self, true, times: int = 5) -> bool:
        for _ in range(times):
            if true(self.vice.look()):
                return True
            self.vice.run()
            time.sleep(self.hold)
        return False

    def _drawn(self, what: str, true, began: int | None = None) -> tuple[int, Look]:
        """The clock when the panel has been drawn and true(look), and that look."""
        limit = time.monotonic() + self.patience
        while True:
            stop = self.vice.stop(5)
            while self.vice.stops:          # the C64 stands at the last one
                stop = self.vice.stop(0)
            if stop:
                look = self.vice.look()
                if true(look):
                    return stop[1], look
                if found := re.match(r"Thinking +(\d+)", look.status):
                    self.depth = int(found[1])
            if self.vice.clock() - began > self.budget if began else time.monotonic() > limit:
                self._fail(f"{what} does not come")

    def reply(self) -> tuple[chess.Move, int]:
        """Its move (also pushed on self.board) and the cycles it thought."""
        if self._hand_over():
            self.vice.watch(DRAWN)
            for _ in range(3):              # never twice: it would play our side too
                self.vice.tap("F1", hold=self.hold)
                if self._sees(lambda look: look.status.startswith("Thinking"), 40):
                    break
        self.depth = 0
        began, look = self._drawn("its search", lambda look: look.status.startswith("Thinking"))
        if self.pieces.read(look) != self.board.board_fen():
            self._fail("its board is not ours", look)
        clock = look.clock(self._colour)
        ended, look = self._drawn("its move", lambda look: not look.status.startswith("Thinking"), began)
        move, look = self._their_move(lambda look, moved: True)
        status, now = look.status, look.clock(self._colour)
        charged = "-" if clock is None or now is None or now < clock else now - clock
        self.log.append(f"move {move.uci()} cycles {ended - began} clock {look.time(self._colour)} charged {charged} "
                        f"depth {self.depth}" + ("" if status == "Your move" else f" says {status}"))
        if "pon" in status:
            self._fail("it ponders", look)
        self._agree(look)
        self.vice.rest()
        return move, ended - began

    def _agree(self, look: Look) -> None:
        """What it says of the end is so. That it says nothing of a draw is no fault: it waits for a claim."""
        mate, over = self.board.is_checkmate(), look.status.startswith(("1-0", "0-1", "1/2"))
        if mate != look.status.startswith(("1-0", "0-1")) or (mate or self.board.is_stalemate()) and not over \
                or over and not mate and not self.board.is_game_over(claim_draw=True):
            self._fail(f"it says {look.status}", look)

    def end(self, uci: str) -> None:
        """Our last move, only to see what it says of the end of the game: a fault is logged."""
        self.board.push_uci(uci)
        try:
            self.vice.wake()
            self._type(self.board.peek(), self.board)
            self._sees(lambda look: not look.status.startswith("Your move"), 10)
            self.log.append(f"end says {self.vice.look().status}")
        except (LeoFault, OSError) as fault:
            self.log.append(f"end fault: {fault}")
