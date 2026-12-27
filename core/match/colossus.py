"""Play one game against Colossus Chess 4.0 on the fast 6502 core.

Colossus is put into two-player mode (Shift-S), given the opening, then told to
take the side to move (Shift-G), so it can play either colour from any line.
To move first ourselves, push() before the first reply().

Board source: $A700 matches the game only while Colossus is waiting for input
(it is scratch space during a search), and it is stored from the computer's
side: mirrored with colours swapped when Colossus plays Black. The text screen
holds no board.

Colossus can think on our time ("prediction", $B49B). Then neither works: $A700 is
scratch, and so is the KERNAL's key buffer while it thinks. With keys=True the moves
are typed on the C64's keyboard matrix, which is what Colossus looks at, and the board
is read from $B327 on, which always holds the game as it is drawn.
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

import chess

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from match_fast import REPO, FastColossus  # noqa: E402
from vice_colossus import legalize_from_to  # noqa: E402

KEYCOLOSSUS = REPO / "core" / "build" / "keycolossus"   # see keycolossus.c
CPU_HZ = 985_248
CHUNK = 500_000
STATIC_CYCLES = 6_000_000      # search stopped without entering its move
BUDGET_CYCLES = 700_000_000     # at the default 10 s a move; both grow with the level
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


def require_files(keys: bool = False) -> None:
    """Raise ColossusMissing naming every file fastcolossus needs and lacks.

    It says so itself only on stderr, which FastColossus discards. The character ROM
    is not among them: without it only the drawn board is blank."""
    runtime = REPO / "build" / "colossus_extract" / "runtime"
    sizes = {REPO / "tools" / "fastcolossus" / "fastcolossus": 1,
             runtime / "ready.ram.bin": 0x10000,
             runtime / "ready_cpu.ram.bin": 0x10000}
    if keys:
        sizes[KEYCOLOSSUS] = 1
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


def best_line_move(screen: str) -> str | None:
    """The first move of the best line. A search that has settled without entering its move
    still shows it there."""
    found = re.search(r"Best line[^)]*\)\s*([a-h][1-8][a-h][1-8])", screen)
    return found and found[1]


class KeyedColossus(FastColossus):
    """Colossus with a keyboard. inject_move() types as a person does who watches the cursor:
    each key is held until it has been taken. While Colossus thinks it looks at the keyboard
    every 10,000 cycles, but only every 240,000 when it sees a mate, and it misses a shorter press.
    """

    # columns of the matrix, each with its rows 0 to 7; "." is a key not needed here
    MATRIX = ("\x14\r......", "3.A4..E.", "5RD6CF..", "7.G8BH..",
              ".......N", "........", "........", "1..2..Q.")
    CURSOR, FROM = 0xB417, 0xB453   # squares as 10 * rank + file; FROM until the next key
    STATE = 0xB42F          # changes at once when the move has been entered
    STEP, GAP, LONGEST = 20_000, 60_000, 1_000_000      # cycles

    def __init__(self) -> None:     # as FastColossus, but for the program
        self.proc = subprocess.Popen(
            [str(KEYCOLOSSUS), "server"], cwd=str(REPO), stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self._expect("READY")

    def press(self, key: str, taken=lambda: False, longest: int = LONGEST) -> None:
        """Hold a key for at least 60,000 cycles and until taken(), but not over longest."""
        column, row = next((c, rows.index(key)) for c, rows in enumerate(self.MATRIX)
                           if key in rows)
        self._send(f"X {column} {row}")
        self._expect("OK")
        self.run(self.GAP)
        held = self.GAP
        while held < longest and not taken():
            self.run(self.STEP)
            held += self.STEP
        self._send("X")
        self._expect("OK")
        self.run(self.GAP)

    def inject_move(self, uci: str) -> None:
        def at(address):
            return self.mem(address, 1)[0]

        for square in (uci[:2], uci[2:4]):
            file, rank = ord(square[0]) - ord("a") + 1, int(square[1])
            self.press(square[1], lambda: at(self.CURSOR) // 10 == rank)
            self.press(square[0].upper(), lambda: at(self.CURSOR) % 10 == file)
            if at(self.CURSOR) != 10 * rank + file:
                return              # never enter another square; the caller types again
            if square == uci[:2]:
                self.press("\r", lambda: at(self.FROM) == 10 * rank + file)
            else:
                waiting = at(self.STATE)
                self.press("\r", lambda: at(self.STATE) != waiting)
        for piece in uci[4:].upper():
            self.press(piece, longest=300_000)


class ColossusGame:
    """seconds is the level that pokes set; the limits that tell a stall grow with it."""

    def __init__(self, opening: list[str], pokes: tuple[tuple[int, int], ...] = (),
                 keys: bool = False, seconds: int = 10) -> None:
        self.keys = keys
        # Longer than its time for 60 moves cannot be thinking.
        self.budget = max(BUDGET_CYCLES, seconds * 60 * CPU_HZ)
        self.static = max(STATIC_CYCLES, STATIC_CYCLES * seconds // 10)
        self.log: list[str] = []    # one line for each reply, see reply()
        self._thinking = 0          # cycles our pending move took
        self._ran = 0               # cycles run on our time since Colossus's last move
        self._turned = False        # the board is drawn with Black at the bottom
        self.retypes = 0        # keys Colossus dropped
        self.best_line = 0      # replies taken from the best line
        self.board = chess.Board()
        for uci in opening:
            self.board.push_uci(uci)          # reject a bad line before booting
        self._pending: str | None = None      # our move, not yet entered
        self._unconfirmed: tuple[int, str] | None = None  # taken from best line
        self._colour: chess.Color | None = None  # Colossus's side, set by Shift-G
        require_files(keys)
        self._col = KeyedColossus() if keys else FastColossus()
        try:
            self._col.disable_prediction()
            self._col.poke(0xB407, [0])       # no opening book
            for addr, value in pokes:
                self._col.poke(addr, [value])
            self._key(0xD3)                   # Shift-S: both sides human
            for ply, move in enumerate(self.board.move_stack, 1):
                self._enter(move.uci(), ply)
                if keys:            # it hears no key while it shows a move
                    self._col.run(4_000_000)
            if keys:
                for addr, value in pokes:
                    if (now := self._col.mem(addr, 1)[0]) != value:
                        raise ColossusStall(f"setting ${addr:04X} is {now}, not {value}")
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

        With keys=True the count begins when the last key is let go. There the key buffer
        may be scratch: it says nothing, and must not be written. A lost key can leave a
        from-square behind, which DEL takes back.
        """
        spent = since = idle = 0
        self._col.inject_move(uci)
        while True:
            self._col.run(CHUNK)
            spent += CHUNK
            since += CHUNK
            if ply in parse_moves(self._col.read_screen()):
                if not self.keys:
                    self._col.poke(0x00C6, [0])
                return since
            if spent >= ENTRY_CYCLES:
                raise ColossusStall(f"{uci} (ply {ply}) not accepted\n"
                                    + self._col.read_screen())
            idle = idle + 1 if self.keys or self._col.mem(0x00C6, 1)[0] == 0 else 0
            if idle >= RETYPE_IDLE:
                if self.keys:
                    self._col.press("\x14", longest=300_000)
                self._col.inject_move(uci)
                self.retypes += 1
                since = idle = 0

    def assumed(self) -> str | None:
        """The move of ours that Colossus expects and thinks about now."""
        found = re.search(r"Assumed:\s*([a-h][1-8])[-x]([a-h][1-8])", self._col.read_screen())
        return found and found[1] + found[2]

    def push(self, uci: str, cycles: int = 0) -> None:
        """Our move, which took so many cycles; it is typed in by the next reply()."""
        if self._pending:
            raise ValueError("push() twice without reply()")
        self.board.push_uci(uci)
        self._pending = uci
        self._thinking = cycles

    def _run_on_our_time(self, cycles: int) -> None:
        self._col.run(cycles)
        self._ran += cycles

    def reply(self) -> tuple[chess.Move, int]:
        """Colossus's move (also pushed on self.board) and the cycles it used.

        If Colossus has moved before, it first runs on for as long as our move took: it may
        think then, and that is not in the cycles. The log says which move it assumed at the
        end of that, "-" for none, how many of the cycles went by until our move was listed,
        what it showed of its search when it replied, and as "think" the cycles really run on
        our time: 0 before its first move, SETTLE_CYCLES at the least later."""
        spent, entry, assumed = 0, 0, None
        if self._pending:
            if self.keys and self._colour is not None:
                self._run_on_our_time(max(0, self._thinking - self._ran))
                assumed = self.assumed()
            spent = entry = self._enter(self._pending, self.board.ply())
            self._pending = None
        elif self._colour is not None:
            raise ValueError("reply() twice without push()")
        ran, self._ran = self._ran, 0
        if self._colour is None:
            self._colour = self.board.turn
            self._turned = not self.board.move_stack    # beginning a game as White turns the board
            spent = entry = 0                 # two-player mode: not thinking
            self._col.poke(0x0277, [0xC7])    # Shift-G: Colossus moves
            self._col.poke(0x00C6, [1])

        ply = self.board.ply() + 1
        positions, changed_at = None, spent
        screen = ""
        while True:
            before, screen = screen, self._col.read_screen()
            moves = parse_moves(screen)
            if self._unconfirmed and self._unconfirmed[0] in moves:
                n, taken = self._unconfirmed
                if moves[n] != taken:
                    raise ColossusStall(f"best line said {taken}, list says "
                                        f"{moves[n]}\n{screen}")
                self._unconfirmed = None
            if ply in moves:
                # What it shows of its search is soon that of the next one.
                shown = re.search(r"Lookahead=\s*(\d+)\s+Positions=\s*(\d+)", before or screen)
                depth, count = map(int, shown.groups()) if shown else (0, 0)
                self._run_on_our_time(SETTLE_CYCLES)
                screen = self._col.read_screen()
                move = self._commit(parse_moves(screen)[ply], screen)
                self.log.append(f"move {move.uci()} cycles {spent} entry {entry} positions {count} "
                                f"depth {depth} assumed {assumed or '-'} think {ran}")
                if self.keys and self.read_board() != self.board.board_fen():
                    raise ColossusStall(f"Colossus's board {self.read_board()} is not "
                                        f"{self.board.board_fen()}\n{screen}")
                return move, spent
            shown = re.search(r"Positions=\s*(\d+)", screen)
            if shown and shown[1] != positions:
                positions, changed_at = shown[1], spent
            elif shown and int(positions) and spent - changed_at >= self.static:
                best = best_line_move(screen)
                if best and self.keys:
                    # Not a reply here: it is not on Colossus's board, so that cannot be compared,
                    # and Colossus may never make it (seen where it hangs, RESULTS.md).
                    raise ColossusStall(f"its search stands still at ply {ply}, best line {best}, "
                                        f"no move listed\n{screen}")
                if best:
                    self._unconfirmed = (ply, best)
                    self.best_line += 1
                    return self._commit(best, screen, listed=False), changed_at
            if spent >= self.budget:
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
        """Piece placement (FEN field) at $A700, or $B327 with keys; only valid after reply(),
        and stale when that reply was taken from the best line (not yet on it)."""
        data = self._col.mem(0xB327 if self.keys else 0xA700, 120)
        rows = []
        for r in range(8):
            row = "".join(_PIECES.get(data[13 + r * 10 + f], "1") for f in range(8))
            rows.append(re.sub(r"1+", lambda m: str(len(m[0])), row))
        placement = "/".join(rows)
        if self.keys or self._colour == chess.BLACK:    # $B327: White's side first, in Black's codes
            placement = chess.BaseBoard(placement).mirror().board_fen()
        if self.keys and self._turned:
            placement = placement[::-1]
        return placement

    def close(self) -> None:
        self._col.close()
