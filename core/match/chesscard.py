"""The Final ChessCard (TASC, 1989) as an engine: chesscard:SECONDS[:BROM].

Its program runs in chesscard.c. The ROMs are not ours and not in the repository: CHESSCARD_ROMS names a directory
in which they are looked for by their SHA-1, whatever the files are called. SECONDS is its level "seconds per move"; its
book is off, and it does not think on our time. Cost is cycles of a PAL C64 in the time that the card took, so that it
can be held against an engine on the C64; the card itself has 5 MHz.
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path

import chess

from engines import BUILD, ModelEngine

SIMULATOR = BUILD / "chesscard"
BROMS = {"1.5": "a9912f82364bb424df9eced39fb709b3ba8a7f9e",
         "3.6": "fa8170606313adeaadad3bbf1ca18cae567e4207"}
DEFAULT_BROM = "1.5"
FRAME = 312 * 63            # cycles
PROMOTIONS = "qrbn"
KING_OF = {chess.A1: chess.E1, chess.H1: chess.E1, chess.A8: chess.E8, chess.H8: chess.E8}      # by corner


def find_rom(version: str) -> Path:
    if version not in BROMS:
        raise ValueError(f"no BROM {version!r}, only {', '.join(BROMS)}")
    folder = os.environ.get("CHESSCARD_ROMS")
    for path in sorted(Path(folder).glob("*")) if folder else []:
        if path.is_file() and path.stat().st_size == 0x8000 \
                and hashlib.sha1(path.read_bytes()).hexdigest() == BROMS[version]:
            return path
    raise FileNotFoundError(f"BROM {version} of The Final ChessCard, 32 KB with SHA-1 {BROMS[version]}, is not in "
                            f"CHESSCARD_ROMS={folder or ''}")


class ChesscardEngine(ModelEngine):
    unit = "cycles"

    def __init__(self, seconds: str, brom: str = DEFAULT_BROM) -> None:
        self.seconds = int(seconds)
        if not 1 <= self.seconds <= 9999:       # what the C64's window takes
            raise ValueError(f"no level of {seconds} seconds a move")
        rom = find_rom(brom)
        if not SIMULATOR.is_file():
            raise FileNotFoundError(f"{SIMULATOR} is not there: make build/chesscard in core")
        super().__init__(str(SIMULATOR), 0, {})
        self.command = [self.binary, str(rom)]
        self.runner, self.binary = self.binary, str(rom)
        self.settings = f"BROM {brom}, {self.seconds} seconds per move, no book, easy mode"

    def new_game(self, opening, fen=None):
        if fen:
            raise ValueError("the card is only played from the initial position here")
        super().new_game(opening)
        self.answers = []
        self.pause = 0

    def push(self, uci, cost=0):
        super().push(uci, cost)
        # The card's clock ticks once a second while we think, so when we stop decides how long its first second is.
        self.pause = cost // FRAME % 50

    def _search(self):
        self.limit = f"seconds {self.seconds} pause {self.pause} board {self._sound_board()}"
        uci, cost = super()._search()
        return self._with_piece(uci), cost

    def _sound_board(self) -> str:
        """The board to set up when the card has no room for more moves, and after how many half-moves it stood.

        A set-up tells the card only the pieces and the side. If a king is at home, the card lets it castle on both
        sides until it sees the king leave, or a rook leave that corner. It knows of no capture en passant, nor whether
        the last move took a piece, which matters to its search. So this is the last board from which the moves since,
        one at least, tell it all that they have told it in the game. A rook taken in its corner tells it nothing."""
        board, seen = self.board.root(), []
        for move in self.board.move_stack:      # seen: the corners for which each move ends the right to castle
            piece = board.piece_at(move.from_square)
            seen.append({corner for corner, king in KING_OF.items() if piece.color == (king == chess.E1) and
                         (piece.piece_type, move.from_square) in ((chess.KING, king), (chess.ROOK, corner))})
            board.push(move)
        gone = set().union(*seen)
        while seen and (len(seen) == len(self.board.move_stack) or board.has_legal_en_passant() or any(
                board.piece_at(KING_OF[c]) == chess.Piece(chess.KING, KING_OF[c] == chess.E1) for c in gone)):
            board.pop()
            gone -= seen.pop()
        return f"{board.board_fen()} {'w' if board.turn else 'b'} {len(seen)}"

    def _with_piece(self, uci: str) -> str:
        """The card tells the piece of a promotion by turning the rank: see chesscard.c."""
        last = 7 if self.board.turn == chess.WHITE else 0
        start = chess.parse_square(uci[:2])
        if self.board.piece_type_at(start) != chess.PAWN or abs(chess.square_rank(start) - last) != 1:
            return uci
        return f"{uci[:3]}{last + 1}{PROMOTIONS[(int(uci[3]) - 1) ^ last]}"

    def _answered(self, reply):
        self.answers.append(" ".join(reply))
