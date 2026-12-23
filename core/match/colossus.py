"""Play one game against Colossus Chess 4.0 on the fast 6502 core.

Colossus is put into two-player mode (Shift-S), given the opening, then told to
take the side to move (Shift-G), so it can play either colour from any line.
To move first ourselves, push() before the first reply().

Board source: $A700 matches the game only while Colossus is waiting for input
(it is scratch space during a search), and it is stored from the computer's
side: mirrored with colours swapped when Colossus plays Black. The text screen
holds no board.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

import chess

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from match_fast import REPO, FastColossus  # noqa: E402
from vice_colossus import legalize_from_to  # noqa: E402

CHUNK = 500_000
STATIC_CYCLES = 6_000_000      # search stopped without entering its move
BUDGET_CYCLES = 700_000_000
# After listing its move Colossus still uses $A700 as scratch for a while (seen
# after castling); 9M cycles was enough in every case tried.
SETTLE_CYCLES = 10_000_000
ENTRY_CYCLES = 60_000_000      # give up entering an opening move
# Chunks with an empty key buffer and no echo before typing again. An accepted
# move takes up to 2.4M cycles to be listed, so a shorter wait re-types (and
# stops charging Colossus for) moves that were never dropped.
RETYPE_IDLE = 8

# Not screen_move_entries(): it loses Black's move after a suffix such as
# "e5xf6EP" or "g7xf8.Q".
_ROW = re.compile(
    r"^\s*(\d+)\s+([a-h][1-8])[-x]([a-h][1-8])\S*"
    r"(?:\s+([a-h][1-8])[-x]([a-h][1-8])\S*)?", re.M)
# $A700 piece codes
_PIECES = {2: "p", 3: "n", 4: "b", 5: "r", 6: "q", 7: "k",
           0xFE: "P", 0xFD: "N", 0xFC: "B", 0xFB: "R", 0xFA: "Q", 0xF9: "K"}


class ColossusStall(Exception):
    """Colossus gave no usable move."""


class ColossusMissing(Exception):
    """Colossus cannot run here. Not a stall, so it must stop a match."""


def require_files() -> None:
    """Raise ColossusMissing naming every file fastcolossus needs and lacks.

    It says so itself only on stderr, which FastColossus discards. The character ROM
    is not among them: without it only the drawn board is blank."""
    runtime = REPO / "build" / "colossus_extract" / "runtime"
    sizes = {REPO / "tools" / "fastcolossus" / "fastcolossus": 1,
             runtime / "ready.ram.bin": 0x10000,
             runtime / "ready_cpu.ram.bin": 0x10000}
    missing = [str(path) for path, size in sizes.items()
               if not path.is_file() or path.stat().st_size < size]
    if missing:
        raise ColossusMissing("Colossus cannot run, missing or cut short: "
                              + ", ".join(missing)
                              + " (see the top of core/Makefile)")


def parse_moves(screen: str) -> dict[int, str]:
    """Move list as {1-based ply: "e2e4"}; correct after the list has scrolled."""
    moves = {}
    for number, f1, t1, f2, t2 in _ROW.findall(screen):
        ply = int(number) * 2 - 1
        moves[ply] = f1 + t1
        if f2:
            moves[ply + 1] = f2 + t2
    return moves


class ColossusGame:
    def __init__(self, opening: list[str],
                 pokes: tuple[tuple[int, int], ...] = ()) -> None:
        self.retypes = 0        # keys Colossus dropped
        self.best_line = 0      # replies taken from the best line
        self.board = chess.Board()
        for uci in opening:
            self.board.push_uci(uci)          # reject a bad line before booting
        self._pending: str | None = None      # our move, not yet entered
        self._unconfirmed: tuple[int, str] | None = None  # taken from best line
        self._colour: chess.Color | None = None  # Colossus's side, set by Shift-G
        require_files()
        self._col = FastColossus()
        try:
            self._col.disable_prediction()
            self._col.poke(0xB407, [0])       # no opening book
            for addr, value in pokes:
                self._col.poke(addr, [value])
            self._key(0xD3)                   # Shift-S: both sides human
            for ply, move in enumerate(self.board.move_stack, 1):
                self._enter(move.uci(), ply)
        except BaseException:
            self.close()
            raise

    def _key(self, code: int) -> None:
        self._col.poke(0x0277, [code])
        self._col.poke(0x00C6, [1])
        self._col.run(4_000_000)

    def _enter(self, uci: str, ply: int) -> int:
        """Type a move until it is listed; returns the cycles since it was last
        typed (earlier attempts are idle time, not Colossus's).

        Colossus can drop keys, so re-type after RETYPE_IDLE chunks with an empty
        buffer and no echo. The buffer is cleared on echo so no copy survives into a
        later move.
        """
        spent = since = idle = 0
        self._col.inject_move(uci)
        while True:
            self._col.run(CHUNK)
            spent += CHUNK
            since += CHUNK
            if ply in parse_moves(self._col.read_screen()):
                self._col.poke(0x00C6, [0])
                return since
            if spent >= ENTRY_CYCLES:
                raise ColossusStall(f"{uci} (ply {ply}) not accepted\n"
                                    + self._col.read_screen())
            idle = idle + 1 if self._col.mem(0x00C6, 1)[0] == 0 else 0
            if idle >= RETYPE_IDLE:
                self._col.inject_move(uci)
                self.retypes += 1
                since = idle = 0

    def push(self, uci: str) -> None:
        """Our move; it is typed in by the next reply()."""
        if self._pending:
            raise ValueError("push() twice without reply()")
        self.board.push_uci(uci)
        self._pending = uci

    def reply(self) -> tuple[chess.Move, int]:
        """Colossus's move (also pushed on self.board) and the cycles it used."""
        spent = 0
        if self._pending:
            spent = self._enter(self._pending, self.board.ply())
            self._pending = None
        elif self._colour is not None:
            raise ValueError("reply() twice without push()")
        if self._colour is None:
            self._colour = self.board.turn
            spent = 0                         # two-player mode: not thinking
            self._col.poke(0x0277, [0xC7])    # Shift-G: Colossus moves
            self._col.poke(0x00C6, [1])

        ply = self.board.ply() + 1
        positions, changed_at = None, spent
        while True:
            screen = self._col.read_screen()
            moves = parse_moves(screen)
            if self._unconfirmed and self._unconfirmed[0] in moves:
                n, taken = self._unconfirmed
                if moves[n] != taken:
                    raise ColossusStall(f"best line said {taken}, list says "
                                        f"{moves[n]}\n{screen}")
                self._unconfirmed = None
            if ply in moves:
                self._col.run(SETTLE_CYCLES)
                screen = self._col.read_screen()
                return self._commit(parse_moves(screen)[ply], screen), spent
            shown = re.search(r"Positions=\s*(\d+)", screen)
            if shown and shown[1] != positions:
                positions, changed_at = shown[1], spent
            elif shown and int(positions) and spent - changed_at >= STATIC_CYCLES:
                best = self._col.pondered_move(screen)
                if best:
                    self._unconfirmed = (ply, best)
                    self.best_line += 1
                    return self._commit(best, screen, listed=False), changed_at
            if spent >= BUDGET_CYCLES:
                raise ColossusStall(f"no reply at ply {ply}\n{screen}")
            self._col.run(CHUNK)
            spent += CHUNK

    def _commit(self, text: str, screen: str, listed: bool = True) -> chess.Move:
        move = legalize_from_to(self.board, text, chess)
        if move is None:
            raise ColossusStall(f"illegal move {text} at {self.board.fen()}\n{screen}")
        if move.promotion:
            # The board only holds the new piece once the move is really made.
            placed = chess.BaseBoard(self.read_board()).piece_at(move.to_square) \
                if listed else None
            if (placed is None or placed.color != self.board.turn
                    or placed.piece_type in (chess.PAWN, chess.KING)):
                raise ColossusStall(f"cannot read promotion {text}\n{screen}")
            move.promotion = placed.piece_type
        self.board.push(move)
        return move

    def read_board(self) -> str:
        """Piece placement (FEN field) at $A700; only valid after reply(), and
        stale when that reply was taken from the best line (not yet on it)."""
        data = self._col.mem(0xA700, 120)
        rows = []
        for r in range(8):
            row = "".join(_PIECES.get(data[13 + r * 10 + f], "1") for f in range(8))
            rows.append(re.sub(r"1+", lambda m: str(len(m[0])), row))
        placement = "/".join(rows)
        if self._colour == chess.BLACK:
            placement = chess.BaseBoard(placement).mirror().board_fen()
        return placement

    def close(self) -> None:
        self._col.close()
