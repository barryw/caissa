"""Play one game against Caissa 5.2 (Friedhelm Wrensch, published by Dynamics), in VICE.

It has nothing to do with the engine of this repository but the name. It is used as a person uses it, see
c64program.py. Its screen is text: 4 x 3 characters for a square, with the names of the ranks and files
beside the board, which it turns. On its input line, a move with ";" as the sixth character is made without
a reply, so the opening is entered in its own game; "P" lets it play the side to move, "N" begins a game and
changes its side, "Z" sets the time for a move, as hours, minutes and seconds.

Time: from our RETURN to the moment that its move is on its board and it asks for the next.
The screen is on, and that counts. It would think in our time too, but VICE stands still then.

The program is not in the repository: build/caissa52/caissa.d64 or CAISSA52=PATH.
"""
from __future__ import annotations

import os
import time
from dataclasses import dataclass
from pathlib import Path

import chess

import c64program
from c64program import CPU_HZ, START, ProgramGame

D64 = Path(os.environ.get("CAISSA52") or Path(__file__).resolve().parents[2] / "build/caissa52/caissa.d64")
D64_SHA256 = "820a8497f1c9f794236f1da802e999d2ba2002d99487ded6bb8fe277b753c6eb"
# What "Z" is given, and the seconds of the C64 after which a search counts as hung.
LEVELS = {"30": ("30 s a move", "00030", 900)}
SCREEN, LIMIT = 0x0400, 0x20DE              # its text, and the time for a move as "0:00:30"
# The upper middle character of each piece. Those of the side at the top have bit 7 too. When it turns the board
# it draws its characters anew: 59 is the piece that begins on the fourth file from the left.
PIECES = {0x41: chess.PAWN, 0x47: chess.KNIGHT, 0x4D: chess.BISHOP, 0x53: chess.ROOK}
PROMOTION = {"q": "d", "r": "t", "b": "l", "n": "s"}
KEYS = {" ": "space", ";": "semicolon"}


def require_files() -> None:
    c64program.require_files("Caissa", "5.2", D64, D64_SHA256)


@dataclass
class Look:
    """What a person sees at one moment."""
    screen: bytes

    def row(self, row: int, first: int = 0) -> str:
        return "".join(chr(c + 64) if c < 32 else chr(c) if c < 64 else "." if c & 0x7F != 0x20 else " "
                       for c in self.screen[40 * row + first:40 * row + 40])

    @property
    def prompt(self) -> str:
        """">" when it waits for a move, ":" when it does not."""
        return self.row(22, 33)[0]

    @property
    def line(self) -> str:
        return self.row(22, 34).rstrip()

    def __str__(self) -> str:
        return "\n".join(self.row(n) for n in range(25))


class Pieces:
    @staticmethod
    def read(look: Look) -> str | None:
        """The board as in a FEN, or None while it is being drawn."""
        board, turned = chess.BaseBoard.empty(), look.row(1)[0] == "1"
        pieces = PIECES | {0x59 + 6 * turned: chess.QUEEN, 0x5F - 6 * turned: chess.KING}
        for square in range(64):
            down, right = divmod(square, 8)
            rank, file = look.row(1 + 3 * down)[0], look.row(24)[2 + 4 * right]
            if rank not in "12345678" or file not in "ABCDEFGH":
                return None
            code = look.screen[120 * down + 2 + 4 * right]
            if code & 0x7F in pieces:
                board.set_piece_at(chess.parse_square(file.lower() + rank),
                                   chess.Piece(pieces[code & 0x7F], (code > 127) == turned))
            elif code not in (0x20, 0x40):
                return None
        return board.board_fen()


class Vice(c64program.Vice):
    def look(self) -> Look:
        """The C64 stands still after it."""
        return Look(self.block(SCREEN, SCREEN + 999))


class Caissa52Game(ProgramGame):
    hold = 0.05
    pieces = Pieces()

    def __init__(self, opening: list[str], level: str = "30", vice=lambda: Vice(D64, "-drive8type", "1541")) -> None:
        self.limit, self.budget = LEVELS[level][1], LEVELS[level][2] * CPU_HZ
        super().__init__(opening, vice)

    def _enter(self, text: str, done) -> None:
        """RETURN is not pressed before the text stands on the input line. The prompt goes when it is taken, and
        what it is for may come later; a mistake shows as FEHLER. Leaves the clock at RETURN."""
        for attempt in range(8):
            hold = self.hold * (1 + attempt)
            for key in text:
                self.vice.tap(KEYS.get(key, key), hold=hold)
            if self._sees(lambda look: look.line == text.upper()):
                self.entered = self.vice.clock()
                self.vice.tap("Return", hold=hold)
                if self._sees(lambda look: done(look) or look.prompt == " ", 10):
                    look = self._wait(f"what {text} is for", lambda look: done(look) or look.line == "FEHLER")
                    if look.line != "FEHLER":
                        return
            self.retypes += 1
            self.log.append(f"{text} typed again, it shows {self.vice.look().line!r}")
            for _ in range(8):
                if not self.vice.look().line:
                    break
                self.vice.tap("BackSpace", hold=hold)
        self._fail(f"{text} is not accepted")

    def _set_up(self) -> None:
        self._wait("the program", lambda look: "ZUG" in look.row(24) and look.prompt in ">:", 60)
        self.vice.warp(False)
        for _ in range(8):                  # it draws lots for its side, "N" changes it, and ours is at the bottom
            self._enter("n", lambda look: not look.line and look.row(24).endswith("  1"))
            if self._sees(lambda look: look.row(1)[0] == "8" and look.prompt == ">"):
                break
        else:
            self._fail("it does not let us be white")
        self._wait("a new game", lambda look: self.pieces.read(look) == START)
        self._enter("z" + self.limit, lambda look: not look.line)
        wanted = f"{self.limit[0]}:{self.limit[1:3]}:{self.limit[3:]}".encode()
        self._wait("the time for a move", lambda look: self.vice.memory(LIMIT, 7) == wanted)

    def _text(self, move: chess.Move) -> str:
        uci = move.uci()
        return uci[:4] + PROMOTION.get(uci[4:], "")

    def _type(self, move: chess.Move, after: chess.Board) -> None:
        """While it does not play yet, no reply is wanted."""
        before, text = after.copy(), self._text(move)
        before.pop()
        if self._colour is None:
            text = f"{text:5};"
        self._enter(text, lambda look: not look.line and self.pieces.read(look) not in (None, before.board_fen()))

    def reply(self) -> tuple[chess.Move, int]:
        """Its move (also pushed on self.board) and the cycles from our RETURN to it."""
        self.vice.wake()
        self.vice.warp(False)               # typing must not give it time to think
        if self._hand_over():
            self._enter("p", lambda look: not look.line)
        began = self.entered
        self.vice.warp(True)
        self.patience = self.budget / CPU_HZ / 4
        move, look = self._their_move(lambda look, moved: look.prompt == ">" or moved and "ATT" in str(look))
        ended = self.vice.clock()
        self.log.append(f"move {move.uci()} cycles {ended - began} depth {look.row(2, 32).strip()} "
                        f"line {look.prompt}{look.line}")
        self.vice.rest()
        return move, ended - began

    def end(self, uci: str) -> None:
        """Our last move, only to see what it says of the end of the game: a fault is logged."""
        self.board.push_uci(uci)
        try:
            self.vice.wake()
            self._type(self.board.peek(), self.board)
            self._sees(lambda look: "ATT" in str(look), 40)
            look = self.vice.look()
            self.log.append(f"end says {look.prompt}{look.line} | {look.row(21, 32)} | {look.row(23, 32)}")
        except (c64program.ProgramFault, OSError) as fault:
            self.log.append(f"end fault: {fault}")
