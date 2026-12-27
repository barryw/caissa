"""What the drivers of the released C64 programs share (quirkafleeg.py, leo.py): VICE, and one game.

A program is used as a person uses it: keys are pressed on the keyboard of the emulated C64, and all
else is read from its screen. Nothing in its memory is written.

Needs VICE (x64sc in the path or X64SC=PATH, with the C64 ROMs) and Xvfb.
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
from pathlib import Path

import chess

from clock import CPU_HZ  # noqa: F401  (for the drivers)
HOLD = 0.03                             # seconds that a key is held, and then not
START = chess.Board().board_fen()


class ProgramFault(Exception):
    """It gave no usable move, or the driver failed: the text has the screen, to see who did."""


class ProgramMissing(Exception):
    """It cannot run here, which must stop a match."""


def x64sc() -> str | None:
    return shutil.which(os.environ.get("X64SC") or "x64sc")


def require_files(name: str, version: str, program: Path, digest: str) -> None:
    """The digest is an MD5 or a SHA-256, by its length."""
    missing = [name for name, there in (("x64sc", x64sc()), ("Xvfb", shutil.which("Xvfb")),
                                        (str(program), program.is_file())) if not there]
    if missing:
        raise ProgramMissing(f"{name} cannot run, missing: " + ", ".join(missing))
    if hashlib.new("md5" if len(digest) == 32 else "sha256", program.read_bytes()).hexdigest() != digest:
        raise ProgramMissing(f"{program} is not version {version}")


class Vice:
    """x64sc in warp on a display of its own, with keys through X and all else through its monitor.
    The C64 stands still from each command to the next run()."""

    PROMPT = re.compile(rb"\(C:\$[0-9a-f]{4}\) $")
    STOP = re.compile(rb"Stop on store [0-9a-f]{4}\).*\n\.C:.* A:([0-9A-F]{2}) .* (\d+)\s*\n")

    def __init__(self, program: Path, *options: str) -> None:
        self.program, self.options, self.processes, self.socket, self.display = program, options, [], None, None
        self.buffer, self.stops, self.running = b"", [], True
        self.home = tempfile.TemporaryDirectory(prefix="c64program-")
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
             *self.options, "-autostart", str(self.program)], env={**os.environ, **directories, "DISPLAY": name})
        limit = time.monotonic() + 60
        while not self.socket:
            try:
                self.socket = socket.create_connection(("127.0.0.1", port), timeout=5)
            except OSError:
                if time.monotonic() > limit or self.vice.poll() is not None:
                    raise ProgramFault("VICE does not start")
                time.sleep(0.1)
        x, self.test = ctypes.CDLL("libX11.so.6"), ctypes.CDLL("libXtst.so.6")
        x.XOpenDisplay.restype, x.XStringToKeysym.restype = ctypes.c_void_p, ctypes.c_ulong
        x.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        x.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        x.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.test.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.x, self.display = x, x.XOpenDisplay(name.encode())
        if not self.display:
            raise ProgramFault("no display")
        # Without these Xlib ends the whole worker, and so the match, when a display goes away. VICE goes with
        # it, and that is a fault of one game.
        self.survive = (ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p)(lambda display: 0),
                        ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p)(lambda display, data: None))
        x.XSetIOErrorHandler.argtypes = [type(self.survive[0])]
        x.XSetIOErrorExitHandler.argtypes = [ctypes.c_void_p, type(self.survive[1]), ctypes.c_void_p]
        x.XSetIOErrorHandler(self.survive[0])
        x.XSetIOErrorExitHandler(self.display, self.survive[1], None)

    def _receive(self, done, seconds: float) -> bool:
        """Reads until done(buffer), or gives up."""
        limit = time.monotonic() + seconds
        while not done(self.buffer):
            self.socket.settimeout(max(0.001, limit - time.monotonic()))
            try:
                more = self.socket.recv(65536)
            except TimeoutError:
                return False
            except ConnectionError:
                more = b""
            if not more:
                time.sleep(0.1)             # until they are reaped
                raise ProgramFault(f"VICE is gone, exits of Xvfb and it: {[p.poll() for p in self.processes]}")
            self.buffer += more
        return True

    def _take_stops(self) -> None:
        for stop in self.STOP.finditer(self.buffer):
            self.stops.append((bool(int(stop[1], 16) & 0x10), int(stop[2])))
        self.buffer = b""

    def command(self, line: str, expected: str = "", again: float | None = None) -> str:
        """The answer, which has to match expected: a prompt more or less does no harm. On a busy machine a line can
        reach VICE together with the "x" before it, and is lost: with again, it is sent once more after so many
        seconds. That is for a command that may be done twice."""
        self.running = False
        wanted = re.compile(expected.encode())
        for seconds in (again, 60) if again else (60,):
            self.socket.sendall(line.encode() + b"\n")
            if self._receive(lambda b: wanted.search(b) and self.PROMPT.search(b), seconds):
                break
        else:
            raise ProgramFault(f"no answer to {line!r} from the monitor: {self.buffer!r}")
        if again and seconds != again:
            self._receive(lambda b: False, 0.5)     # the first may only have been late: its answer too
        answer = self.buffer.decode("latin1")
        self._take_stops()
        return answer

    def run(self) -> None:
        if not self.running:
            self.running = True
            self.socket.sendall(b"x\n")

    def stop(self, seconds: float) -> tuple[bool, int] | None:
        """Runs to the next write to the address that is watched: (bit 4 of what was written, which
        in $D011 is the screen, the clock). None if there is none."""
        if not self.stops:
            self.run()
            if not self._receive(lambda b: self.STOP.search(b) and self.PROMPT.search(b), seconds):
                return None
            self.running = False
            self._take_stops()
        return self.stops.pop(0)

    def clock(self) -> int:
        return int(re.search(r"Stopwatch: +(\d+)", self.command("sw", r"Stopwatch: +\d+\s"))[1])

    def watch(self, address: int = 0xD011) -> None:
        self.command(f"watch store {address:04x}", "WATCH: ")

    def quiet(self, line: str) -> None:
        """A command that answers only with a prompt. The C64 is stopped first: else the prompt of the
        stop passes for the answer, and the next line reaches VICE together with this one and is lost."""
        if self.running:
            self.clock()
        self.command(line)

    def warp(self, on: bool) -> None:
        self.quiet(f"warp {'on' if on else 'off'}")

    def memory(self, address: int, count: int) -> bytes:
        last = address + (count - 1) // 16 * 16
        text = self.command(f"m {address:04x} {address + count - 1:04x}", rf"C:{last:04x} .*\n")
        lines = {int(where, 16): bytes.fromhex(data) for where, data in
                 re.findall(r"C:([0-9a-f]{4})((?: +[0-9a-f]{2}\b){1,16})", text)}
        data = b"".join(lines.get(n, b"") for n in range(address, address + count, 16))
        if len(data) < count:
            raise ProgramFault(f"the monitor does not show {address:04x}: {text}")
        return data[:count]

    def block(self, first: int, last: int) -> bytes:
        """As memory(), through a file: 3 ms for 16 KB instead of 300."""
        file = Path(self.home.name) / "block"
        self.command(f'bsave "{file}" 0 {first:04x} {last:04x}', "Saving file.*\n", again=5)
        data = file.read_bytes()
        if len(data) != last + 1 - first:
            raise ProgramFault(f"the monitor saved {len(data)} bytes from {first:04x} to {last:04x}")
        return data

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
        if self.display and self.processes[0].poll() is None:   # to close one that has gone ends us too
            self.x.XCloseDisplay(self.display)
        self.display = None
        if self.socket:
            self.socket.close()
        for process in reversed(self.processes):        # VICE before its display
            process.kill()
            process.wait()
        self.processes = []
        self.home.cleanup()


class ProgramGame:
    """One game. What a program has of its own is in _set_up(), _type() and reply(); its self.pieces
    reads the board from what vice.look() returns."""

    hold = HOLD
    patience = 20                       # seconds for anything that is no search

    def __init__(self, opening: list[str], vice) -> None:
        self.board = chess.Board()
        for uci in opening:
            self.board.push_uci(uci)            # reject a bad line before booting
        self.log: list[str] = []                # one line for each reply, see reply()
        self.retypes = 0                        # keys that had to be typed again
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
                if attempt == 2 or not isinstance(fault, (ProgramFault, OSError)):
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

    def _fail(self, what: str, look=None) -> None:
        raise ProgramFault(f"{what}, ply {self.board.ply()}, {self.board.fen()}\n{look or self.vice.look()}")

    def _wait(self, what: str, true, seconds: float | None = None):
        limit = time.monotonic() + (seconds or self.patience)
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
                time.sleep(self.hold)
            self.vice.tap(*keys, hold=self.hold)
        self._fail(f"cannot set {what}")

    def _sees(self, true, times: int = 5) -> bool:
        for _ in range(times):
            if true(self.vice.look()):
                return True
            self.vice.run()
            time.sleep(self.hold)
        return False

    def _once(self, key: str, true, waits) -> None:
        """A key after which it may think, when one more would spoil that. It is typed again only if, after a
        long time, waits(look): the screen is still as it was before the key. A look goes on by one stop of VICE
        at the most, and they are up to 10 from the key to the search. A key is lost now and then, when VICE
        stands at such a stop while it is down."""
        for _ in range(10):
            self.vice.tap(key, hold=self.hold)
            if self._sees(true, 200):
                return
            if not waits(self.vice.look()):         # it has arrived
                self._wait(f"what {key} is for", true)
                return
            self.retypes += 1
            self.log.append(f"{key} typed again")
        self._fail(f"{key} does nothing")

    def push(self, uci: str) -> None:
        """Our move; it is typed in by the next reply()."""
        if self._pending:
            raise ValueError("push() twice without reply()")
        self.board.push_uci(uci)
        self._pending = uci

    def _hand_over(self) -> bool:
        """Types our move, if there is one. True if it does not play yet and has to be told to."""
        self.vice.wake()
        if self._pending:
            self._type(self.board.peek(), self.board)
        elif self._colour is not None:
            raise ValueError("reply() twice without push()")
        self._pending = None
        first, self._colour = self._colour is None, self.board.turn
        return first

    def _their_move(self, ended):
        """The move that its board shows once ended(look, whether that is a legal move), pushed on ours
        too, and that look."""
        after = {}
        for move in self.board.legal_moves:
            self.board.push(move)
            after[self.board.board_fen()] = move
            self.board.pop()

        def shown(look):
            moved = self.pieces.read(look) in after
            return ended(look, moved) and moved
        look = self._wait("a legal move", shown)
        self.board.push(move := after[self.pieces.read(look)])
        return move, look

    def close(self) -> None:
        self.vice.close()
