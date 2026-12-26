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

import ctypes
import hashlib
import os
import re
import shutil
import signal
import socket
import subprocess
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path

import chess

from clock import CPU_HZ, OverTime

PRG = Path(os.environ.get("QUIRKAFLEEG") or
           Path(__file__).resolve().parents[1] / "build/quirkafleeg/quirkafleeg-c64-v1.4.0.prg")
PRG_MD5 = "11171eef80f3c6588fdbd0b3935dc770"
# What the panel says of a level, and the seconds of the C64 after which a search counts as hung.
LEVELS = {"15": ("15 s per move", 300), "tournament": ("40/2h + 20/1h", 7200)}
BLUE = 6                                # the border when the screen will be off, until the first search
GOES_ON = ("YOUR MOVE", "CHECK")
OVER = ("CHECKMATE", "STALEMATE", "DRAW")
HOLD = 0.03                             # seconds that a key is held, and then not
PATIENCE = 20                           # seconds for anything that is no search
START = chess.Board().board_fen()
PANEL = 25                              # its first column
STATUS, SCORE, SWITCHES, LEVEL, BOOK = 6, 7, 15, 16, 17      # rows


class QuirkafleegFault(Exception):
    """It gave no usable move, or the driver failed: the text has the screen, to see who did."""


class QuirkafleegMissing(Exception):
    """It cannot run here, which must stop a match."""


def x64sc() -> str | None:
    return shutil.which(os.environ.get("X64SC") or "x64sc")


def require_files() -> None:
    missing = [name for name, there in (("x64sc", x64sc()), ("Xvfb", shutil.which("Xvfb")),
                                        (str(PRG), PRG.is_file())) if not there]
    if missing:
        raise QuirkafleegMissing("Quirkafleeg cannot run, missing: " + ", ".join(missing))
    if hashlib.md5(PRG.read_bytes()).hexdigest() != PRG_MD5:
        raise QuirkafleegMissing(f"{PRG} is not version 1.4.0")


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


class Vice:
    """x64sc in warp on a display of its own, with keys through X and all else through its monitor.
    The C64 stands still from each command to the next run()."""

    PROMPT = re.compile(rb"\(C:\$[0-9a-f]{4}\) $")
    STOP = re.compile(rb"Stop on store d011\).*\n\.C:.* A:([0-9A-F]{2}) .* (\d+)\s*\n")

    def __init__(self) -> None:
        self.processes, self.socket, self.display = [], None, None
        self.buffer, self.stops, self.running = b"", [], True
        self.home = tempfile.TemporaryDirectory(prefix="quirkafleeg-")
        try:
            self._start()
        except BaseException:
            self.close()
            raise

    def _popen(self, command, **more) -> subprocess.Popen:
        # Nothing may be left behind, even when a worker of the match is killed.
        with_me = ["setpriv", "--pdeathsig", "KILL"] if shutil.which("setpriv") else []
        process = subprocess.Popen([*with_me, *command], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL, **more)
        self.processes.append(process)
        return process

    def _start(self) -> None:
        end, other = os.pipe()
        with open(end, "rb") as told:
            self._popen(["Xvfb", "-displayfd", str(other), "-screen", "0", "800x600x24", "-nolisten", "tcp"],
                        pass_fds=[other])
            os.close(other)
            name = ":" + told.readline().decode().strip()
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        directories = {f"XDG_{kind}_HOME": self.home.name for kind in ("CONFIG", "CACHE", "STATE")}
        self.vice = self._popen(
            [x64sc(), "-default", "-pal", "-warp", "+sound", "-remotemonitor", "-remotemonitoraddress",
             f"ip4://127.0.0.1:{port}", "-keepmonopen", "-jamaction", "1", "-autostartprgmode", "1",
             "-autostart", str(PRG)], env={**os.environ, **directories, "DISPLAY": name})
        limit = time.monotonic() + 60
        while not self.socket:
            try:
                self.socket = socket.create_connection(("127.0.0.1", port), timeout=5)
            except OSError:
                if time.monotonic() > limit or self.vice.poll() is not None:
                    raise QuirkafleegFault("VICE does not start")
                time.sleep(0.1)
        x, self.test = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXtst.so.6")
        x.XOpenDisplay.restype, x.XStringToKeysym.restype = ctypes.c_void_p, ctypes.c_ulong
        x.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        x.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.test.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.x, self.display = x, x.XOpenDisplay(name.encode())
        if not self.display:
            raise QuirkafleegFault("no display")

    def _receive(self, done, seconds: float) -> bool:
        """Reads until done(buffer), or gives up."""
        limit = time.monotonic() + seconds
        while not done(self.buffer):
            self.socket.settimeout(max(0.001, limit - time.monotonic()))
            try:
                more = self.socket.recv(65536)
            except TimeoutError:
                return False
            if not more:
                raise QuirkafleegFault("VICE is gone")
            self.buffer += more
        return True

    def _take_stops(self) -> None:
        for stop in self.STOP.finditer(self.buffer):
            self.stops.append((bool(int(stop[1], 16) & 0x10), int(stop[2])))
        self.buffer = b""

    def command(self, line: str, expected: str = "") -> str:
        """The answer, which has to match expected: a prompt more or less does no harm."""
        self.running = False
        self.socket.sendall(line.encode() + b"\n")
        wanted = re.compile(expected.encode())
        if not self._receive(lambda b: wanted.search(b) and self.PROMPT.search(b), 60):
            raise QuirkafleegFault(f"no answer to {line!r} from the monitor: {self.buffer!r}")
        answer = self.buffer.decode("latin1")
        self._take_stops()
        return answer

    def run(self) -> None:
        if not self.running:
            self.running = True
            self.socket.sendall(b"x\n")

    def stop(self, seconds: float) -> tuple[bool, int] | None:
        """Runs to the next write to $D011: (is the screen on, the clock). None if there is none."""
        if not self.stops:
            self.run()
            if not self._receive(lambda b: self.STOP.search(b) and self.PROMPT.search(b), seconds):
                return None
            self.running = False
            self._take_stops()
        return self.stops.pop(0)

    def clock(self) -> int:
        return int(re.search(r"Stopwatch: +(\d+)", self.command("sw", r"Stopwatch: +\d+\s"))[1])

    def watch(self) -> None:
        self.command("watch store d011", "WATCH: ")

    def warp(self, on: bool) -> None:
        self.command(f"warp {'on' if on else 'off'}")

    def memory(self, address: int, count: int) -> bytes:
        last = address + (count - 1) // 16 * 16
        text = self.command(f"m {address:04x} {address + count - 1:04x}", rf"C:{last:04x} .*\n")
        lines = {int(where, 16): bytes.fromhex(data) for where, data in
                 re.findall(r"C:([0-9a-f]{4})((?: +[0-9a-f]{2}\b){1,16})", text)}
        data = b"".join(lines.get(n, b"") for n in range(address, address + count, 16))
        if len(data) < count:
            raise QuirkafleegFault(f"the monitor does not show {address:04x}: {text}")
        return data[:count]

    def look(self) -> Look:
        """The C64 stands still after it."""
        vic = self.memory(0xD000, 0x2F)
        bank = (3 - (self.memory(0xDD00, 1)[0] & 3)) * 0x4000
        return Look(self.memory(bank + (vic[0x18] >> 4) * 0x400, 1000), self.memory(0xD800, 1000), vic)

    def tap(self, *names: str, hold: float = HOLD) -> None:
        """Presses the keys, by their X names, and lets them go in reverse, with that many seconds after each.
        Not F2 or F4: VICE adds the SHIFT, and on a busy machine it came too late once, so F2 was F1."""
        self.run()
        codes = [self.x.XKeysymToKeycode(self.display, self.x.XStringToKeysym(n.encode())) for n in names]
        for code, down in [(code, 1) for code in codes] + [(code, 0) for code in codes[::-1]]:
            self.test.XTestFakeKeyEvent(self.display, code, down, 0)
            self.x.XSync(self.display, 0)
            time.sleep(hold)

    def rest(self) -> None:
        """No processor time while the other side thinks: the monitor of VICE waits in a busy loop."""
        self.clock()
        self.vice.send_signal(signal.SIGSTOP)

    def wake(self) -> None:
        self.vice.send_signal(signal.SIGCONT)

    def close(self) -> None:
        if self.display:
            self.x.XCloseDisplay(self.display)
            self.display = None
        if self.socket:
            self.socket.close()
        for process in reversed(self.processes):        # VICE before its display
            process.kill()
            process.wait()
        self.processes = []
        self.home.cleanup()


class QuirkafleegGame:
    def __init__(self, opening: list[str], level: str = "15", vice=Vice) -> None:
        self.level, self.budget = LEVELS[level][0], LEVELS[level][1] * CPU_HZ
        self.board = chess.Board()
        for uci in opening:
            self.board.push_uci(uci)            # reject a bad line before booting
        self.log: list[str] = []                # one line for each reply, see reply()
        self.retypes = 0                        # moves of ours that had to be typed again
        self._pending: str | None = None
        self._colour: chess.Color | None = None  # its side, once it plays
        for attempt in range(3):            # nothing has been played yet: a fault here is the driver's
            self.vice = vice()
            try:
                self._set_up()
                self._enter_opening()
                break
            except BaseException as fault:
                self.close()
                if attempt == 2 or not isinstance(fault, (QuirkafleegFault, OSError)):
                    raise
                self.log.append(f"set up again: {fault}")

    def _enter_opening(self) -> None:
        shown = chess.Board()
        self.vice.warp(False)               # entering must not eat up its clock
        for move in self.board.move_stack:
            shown.push(move)
            self._type(move, shown)
            self._wait("our move", lambda look: self.pieces.read(look) == shown.board_fen())
        self.vice.warp(True)
        self.vice.rest()

    def _fail(self, what: str, look: Look | None = None) -> None:
        raise QuirkafleegFault(f"{what}, ply {self.board.ply()}, {self.board.fen()}\n{look or self.vice.look()}")

    def _wait(self, what: str, true, seconds: float | None = None) -> Look:
        limit = time.monotonic() + (seconds or PATIENCE)
        while not true(look := self.vice.look()):
            if time.monotonic() > limit:
                self._fail(f"{what} does not come", look)
            self.vice.run()
            time.sleep(0.01)
        return look

    def _press(self, what: str, true, *keys: str) -> None:
        """A key until the screen shows what it is for. It may be so already."""
        for _ in range(20):
            for _ in range(5):          # a key takes a moment to show
                if true(self.vice.look()):
                    return
                self.vice.run()
                time.sleep(HOLD)
            self.vice.tap(*keys)
        self._fail(f"cannot set {what}")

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
            hold = HOLD * (1 + attempt)
            for key in name[:4]:
                self.vice.tap(key, hold=hold)
            for _ in range(5):
                look = self.vice.look()
                self.vice.run()
                if (look.sprite(3), look.sprite(0)) == (move.from_square, move.to_square):
                    break
                time.sleep(HOLD)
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
                time.sleep(HOLD)
            self.retypes += 1
        self._fail(f"{name} is not accepted")

    def push(self, uci: str) -> None:
        """Our move; it is typed in by the next reply()."""
        if self._pending:
            raise ValueError("push() twice without reply()")
        self.board.push_uci(uci)
        self._pending = uci

    def _stop(self, what: str, screen_on: bool, began: int | None = None) -> int:
        """The clock when it switches the screen off or on."""
        limit = time.monotonic() + PATIENCE
        while not (stop := self.vice.stop(5)):
            if self.vice.clock() - began > self.budget if began else time.monotonic() > limit:
                self._fail(f"{what} does not come")
        if stop[0] != screen_on:
            self._fail(f"{what} does not come, but the other")
        return stop[1]

    def reply(self) -> tuple[chess.Move, int]:
        """Its move (also pushed on self.board) and the cycles it thought."""
        self.vice.wake()
        if self._pending:
            self._type(self.board.peek(), self.board)
        elif self._colour is not None:
            raise ValueError("reply() twice without push()")
        self._pending = None
        if self._colour is None:
            self._colour = self.board.turn
            self.vice.tap("F1")
            self._press("it to play", lambda look: self.vice.stops or look.panel(STATUS) == "THINKING...", "F1")
        began = self._stop("its search", False)
        look = self.vice.look()
        if self.pieces.read(look) != self.board.board_fen() or not self._set(look):
            self._fail("its board or its settings are not ours", look)
        clock = look.clock(self._colour)
        cycles = self._stop("its move", True, began) - began
        after = {}
        for move in self.board.legal_moves:
            self.board.push(move)
            after[self.board.board_fen()] = move
            self.board.pop()
        said = [""]

        def moved(look):
            said.append(look.panel(STATUS))
            if said[-1] in GOES_ON:
                return self.pieces.read(look) in after
            return said[-1] != "THINKING..." and said[-1] == said[-2]       # not half written
        look = self._wait("a legal move", moved)
        status = said[-1]
        if "TIME" in status:
            self.log.append(f"lost on time, it says {status}, {cycles} cycles for this move")
            raise OverTime(self.log[-1])
        if self.pieces.read(look) not in after:
            self._fail(f"it says {status}", look)
        move = after[self.pieces.read(look)]
        self.board.push(move)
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
                time.sleep(HOLD)
            self.log.append(f"end says {'nothing, it thinks' if self.vice.stops else look.panel(STATUS)}")
        except (QuirkafleegFault, OSError) as fault:
            self.log.append(f"end fault: {fault}")

    def close(self) -> None:
        self.vice.close()
