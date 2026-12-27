"""Play one game against Quirkafleeg C64 1.4.0, the released program, in VICE.

It is used as a person uses it: keys are pressed on the keyboard of the emulated C64, and the board,
the clocks and what the program says are read from its screen. Nothing in its memory is written.
With the screen off it shows no depth.
Its side is not fixed: after "s" and RETURN it waits, so the opening is entered for both sides in its
own game, and F1 lets it play the side to move from there on.

Time: with F4 it switches the screen off for as long as it thinks. VICE stops at both of these writes
to $D011 and tells its cycle counter; the difference is the cost of the move. The way from our RETURN
to the first (about 40,000 cycles) and from the second to its move on the board (about 100,000) are
not in it.

Needs VICE (x64sc in the path or X64SC=PATH, with the C64 ROMs), Xvfb and the program, which is not in
the repository: core/build/quirkafleeg/quirkafleeg-c64-v1.4.0.prg or QUIRKAFLEEG=PATH.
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
from c64program import ProgramFault as QuirkafleegFault
from c64program import ProgramMissing as QuirkafleegMissing
from clock import OverTime

PRG = Path(os.environ.get("QUIRKAFLEEG") or
           Path(__file__).resolve().parents[1] / "build/quirkafleeg/quirkafleeg-c64-v1.4.0.prg")
PRG_MD5 = "11171eef80f3c6588fdbd0b3935dc770"
# What the panel says of a level, and the seconds of the C64 after which a search counts as hung.
LEVELS = {"15": ("15 s per move", 300), "tournament": ("40/2h + 20/1h", 7200)}
BLUE = 6                                # the border when the screen will be off, until the first search
GOES_ON = ("YOUR MOVE", "CHECK")
OVER = ("CHECKMATE", "STALEMATE", "DRAW")
PANEL = 25                              # its first column
STATUS, SCORE, SWITCHES, LEVEL, BOOK = 6, 7, 15, 16, 17      # rows


def require_files() -> None:
    c64program.require_files("Quirkafleeg", "1.4.0", PRG, PRG_MD5)


@dataclass
class Look:
    """What a person sees at one moment."""
    cells: bytes        # 25 rows of 40 screen codes
    colours: bytes      # of the cells
    vic: bytes          # the registers from $D000: sprites and border

    def rows(self) -> list[str]:
        def letter(code):
            code &= 0x7F
            return chr(code + 96) if 0 < code < 27 else chr(code) if 32 <= code < 96 else "."
        text = "".join(map(letter, self.cells))
        return [text[n:n + 40] for n in range(0, 1000, 40)]

    def panel(self, row: int) -> str:
        return self.rows()[row][PANEL:].strip()

    def glyphs(self) -> dict[int, tuple[bytes, int]]:
        """For each square its 9 characters and the colour of the middle one."""
        found = {}
        for square in chess.SQUARES:
            at = (7 - chess.square_rank(square)) * 120 + 1 + 3 * chess.square_file(square)
            found[square] = (b"".join(self.cells[at + n:at + n + 3] for n in (0, 40, 80)),
                             self.colours[at + 41] & 15)
        return found

    def sprite(self, number: int) -> int | None:
        """The square that a frame is on. 0 is the cursor, 3 the piece that has been selected."""
        x, y = self.vic[2 * number], self.vic[2 * number + 1]
        if not self.vic[0x15] >> number & 1 or self.vic[0x10] >> number & 1:
            return None
        (file, dx), (rank, dy) = divmod(x - 0x20, 24), divmod(0xDC - y, 24)
        return chess.square(file, rank) if not dx and not dy and 0 <= file < 8 and 0 <= rank < 8 else None

    def clock(self, colour: chess.Color) -> int:
        """Its clock of that side, in seconds."""
        found = re.search(rf"{chess.COLOR_NAMES[colour].capitalize()} +(\d+):(\d\d):(\d\d)",
                          "\n".join(self.rows()))
        if not found:
            raise QuirkafleegFault("no clock\n" + str(self))
        hours, minutes, seconds = map(int, found.groups())
        return hours * 3600 + minutes * 60 + seconds

    def __str__(self) -> str:
        return "\n".join(self.rows())


class Pieces:
    """Its drawings, learned from the board of a new game. They are the same for both sides, which
    have different colours, and there is one for a light and one for a dark square."""

    def __init__(self, look: Look) -> None:
        board, glyphs = chess.Board(), look.glyphs()
        self.types = {shape: board.piece_type_at(square) for square, (shape, _) in glyphs.items()}
        self.sides = {glyphs[square][1]: board.color_at(square) for square in (chess.A2, chess.A7)}
        if len(self.types) != 14 or len(self.sides) != 2 or self.read(look) != START:
            raise QuirkafleegFault("this is not the board of a new game\n" + str(look))

    def read(self, look: Look) -> str | None:
        """The board as in a FEN, or None while it is being drawn."""
        board = chess.BaseBoard.empty()
        for square, (shape, colour) in look.glyphs().items():
            if shape not in self.types or self.types[shape] and colour not in self.sides:
                return None
            if self.types[shape]:
                board.set_piece_at(square, chess.Piece(self.types[shape], self.sides[colour]))
        return board.board_fen()


class Vice(c64program.Vice):
    def look(self) -> Look:
        """The C64 stands still after it."""
        vic = self.memory(0xD000, 0x2F)
        bank = (3 - (self.memory(0xDD00, 1)[0] & 3)) * 0x4000
        return Look(self.memory(bank + (vic[0x18] >> 4) * 0x400, 1000), self.memory(0xD800, 1000), vic)


class QuirkafleegGame(ProgramGame):
    def __init__(self, opening: list[str], level: str = "15", vice=lambda: Vice(PRG)) -> None:
        self.level, self.budget = LEVELS[level][0], LEVELS[level][1] * CPU_HZ
        super().__init__(opening, vice)

    def _set_up(self) -> None:
        self._wait("the program", lambda look: look.panel(STATUS) == "YOUR MOVE", 60)
        self.pieces = Pieces(self.vice.look())
        self._press("the book off", lambda look: look.panel(BOOK) == "Book off", "Shift_L", "F1")
        self._press("sound off", lambda look: look.panel(SWITCHES) in ("Sound off", "Pond+snd off"), "m")
        self._press("pondering off", lambda look: look.panel(SWITCHES) == "Pond+snd off", "p")
        self._press("the screen off", lambda look: look.vic[0x20] & 15 == BLUE, "Shift_L", "F3")
        self._press("the level", lambda look: look.panel(LEVEL) == self.level, "F5")
        self._press("set-up mode", lambda look: look.panel(STATUS).startswith("SETUP"), "s")
        self._press("the end of set-up", lambda look: look.panel(STATUS) == "YOUR MOVE", "Return")
        if (not self._set(look := self.vice.look()) or look.vic[0x20] & 15 != BLUE
                or self.pieces.read(look) != START):
            self._fail("the settings are not as they were set", look)
        self.vice.watch()

    def _set(self, look: Look) -> bool:
        return (look.panel(BOOK), look.panel(SWITCHES), look.panel(LEVEL)) \
            == ("Book off", "Pond+snd off", self.level)

    def _type(self, move: chess.Move, after: chess.Board) -> None:
        """RETURN is not pressed before both frames are where they belong."""
        name = move.uci()
        for attempt in range(8):
            hold = self.hold * (1 + attempt)
            for key in name[:4]:
                self.vice.tap(key, hold=hold)
            for _ in range(5):
                look = self.vice.look()
                self.vice.run()
                if (look.sprite(3), look.sprite(0)) == (move.from_square, move.to_square):
                    break
                time.sleep(self.hold)
            else:
                self.retypes += 1
                continue
            self.vice.tap("Return", hold=hold)
            if move.promotion:
                time.sleep(hold)
                self.vice.tap(name[4], hold=hold)
            # At the latest with the start of its search our move is on the board.
            for _ in range(20):
                if self.vice.stops or self.pieces.read(self.vice.look()) == after.board_fen():
                    return
                self.vice.run()
                time.sleep(self.hold)
            self.retypes += 1
        self._fail(f"{name} is not accepted")

    def _stop(self, what: str, screen_on: bool, began: int | None = None) -> int:
        """The clock when it switches the screen off or on."""
        limit = time.monotonic() + self.patience
        while not (stop := self.vice.stop(5)):
            if self.vice.clock() - began > self.budget if began else time.monotonic() > limit:
                self._fail(f"{what} does not come")
        if stop[0] != screen_on:
            self._fail(f"{what} does not come, but the other")
        return stop[1]

    def reply(self) -> tuple[chess.Move, int]:
        """Its move (also pushed on self.board) and the cycles it thought."""
        if self._hand_over():
            self._once("F1", lambda look: self.vice.stops or look.panel(STATUS) == "THINKING...", lambda look:
                       not self.vice.stops and look.panel(STATUS) in GOES_ON
                       and self.pieces.read(look) == self.board.board_fen())
        began = self._stop("its search", False)
        look = self.vice.look()
        if self.pieces.read(look) != self.board.board_fen() or not self._set(look):
            self._fail("its board or its settings are not ours", look)
        clock = look.clock(self._colour)
        cycles = self._stop("its move", True, began) - began
        said = [""]

        def ended(look, moved):
            said.append(look.panel(STATUS))
            if said[-1] in GOES_ON:
                return True
            if said[-1] == "THINKING..." or said[-1] != said[-2]:           # or half written
                return False
            if "TIME" in said[-1]:
                self.log.append(f"lost on time, it says {said[-1]}, {cycles} cycles for this move")
                raise OverTime(self.log[-1])
            if not moved:
                self._fail(f"it says {said[-1]}", look)
            return True
        move, look = self._their_move(ended)
        status = said[-1]
        spent = abs(look.clock(self._colour) - clock)
        self.log.append(f"move {move.uci()} cycles {cycles} "
                        f"clock {look.clock(self._colour)} charged {spent} score {look.panel(SCORE) or '-'}"
                        + ("" if status in GOES_ON else f" says {status}"))
        drawn = (self.board.is_repetition(3) or self.board.is_fifty_moves()
                 or self.board.is_insufficient_material())
        over = ("CHECKMATE" if self.board.is_checkmate() else "STALEMATE" if self.board.is_stalemate()
                else "DRAW" if drawn else None)
        if status in GOES_ON:
            wrong = over in ("CHECKMATE", "STALEMATE")      # it plays on in some drawn positions
        else:
            wrong = not over or not status.startswith(over)
        if wrong:
            self._fail(f"it says {status}", look)
        self.vice.rest()
        return move, cycles

    def end(self, uci: str) -> None:
        """Our last move, only to see what it says of the end of the game: a fault is logged."""
        self.board.push_uci(uci)
        try:
            self.vice.wake()
            self._type(self.board.peek(), self.board)
            limit = time.monotonic() + 1
            while not self.vice.stops and time.monotonic() < limit \
                    and not (look := self.vice.look()).panel(STATUS).startswith(OVER):
                self.vice.run()
                time.sleep(self.hold)
            self.log.append(f"end says {'nothing, it thinks' if self.vice.stops else look.panel(STATUS)}")
        except (QuirkafleegFault, OSError) as fault:
            self.log.append(f"end fault: {fault}")
