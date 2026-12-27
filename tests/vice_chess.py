"""The game of examples/chess in VICE, PAL and NTSC: every test of test_chess.py again, with the KERNAL's own keys, clock and
interrupt, outside `make test`. `make test-game` runs it.

It needs VICE with the C64 ROMs (X64SC=PATH, which may be a script that calls it with other ROMs) and its c1541. One VICE
for all tests of a model: the game goes back to its beginning by its own keys. The pictures go to build/chess."""
import os
import re
import subprocess
import time

import chess
import pytest

from test_chess import *  # noqa: F403
from test_chess import BLACK, DELETE, LAST, MESSAGE, NEW, PLAYER, PROGRAM, PROMPT, READY, SCREEN, STATE, SURE, WHITE, Game
from test_shadow import ROOT, make
from vice_check import Vice

PICTURES = ROOT / "build/chess"
MONITOR = re.compile(rb"\(C:\$[0-9a-f]{4}\) $")


class Machine(Vice):
    """The C64 stands still but in go_on and until_drawn. Its answers are read as soon as they are complete: Vice waits 150
    milliseconds each time, and there are thousands of questions here."""
    model = None

    def ask(self, line, until=b""):
        """What the monitor says to a line, up to the prompt after `until`. A line also stops the C64."""
        self.monitor.sock.sendall(line.encode() + b"\n")
        said = b""
        while not (re.search(until, said) and MONITOR.search(said)):
            more = self.monitor.sock.recv(65536)
            assert more, f"VICE is gone. {line}: {said}"
            said += more
        return said.decode("latin1")

    def ready(self):
        """Stops at the end of the line that says who is to move, but only in until_drawn."""
        self.monitor.sock.settimeout(120)
        said = self.ask(f"break store {SCREEN + 40 * STATE + 39:04x}", rb"(BREAK|WATCH): \d+")
        self.watch = int(re.search(r"(?:BREAK|WATCH): (\d+)", said)[1])
        self.ask(f"disable {self.watch}")

    def read(self, address, count):
        last = address + (count - 1) // 16 * 16
        text = self.ask(f"m {address:04x} {address + count - 1:04x}", rf">C:{last:04x}.*\n".encode())
        return bytes(int(h, 16) for line in re.findall(r">C:[0-9a-f]{4}((?: +[0-9a-f]{2}\b)+)", text) for h in line.split()[:16])[:count]

    def type(self, keys):
        self.ask("keybuf " + "".join(k if k.isascii() and k.isalnum() else f"\\x{ord(k):02x}" for k in keys))

    def go_on(self):
        self.monitor.sock.sendall(b"x\n")
        time.sleep(0.02)
        self.ask("m 00a0 00a0", rb">C:00a0")

    def until_drawn(self, seconds=20):
        self.ask(f"enable {self.watch}")
        self.ask("x", rb"Stop on +store")
        self.ask(f"disable {self.watch}")


@pytest.fixture(scope="module", params=["pal", "ntsc"])
def machine(request, tmp_path_factory):
    made = make("game")
    assert made.returncode == 0, made.stdout + made.stderr
    where = tmp_path_factory.mktemp("vice")
    subprocess.run([os.environ.get("C1541", "c1541"), "-format", "chess,64", "d64", where / "chess.d64", "-write", PROGRAM, "chess"],
                   check=True, capture_output=True)
    (where / "run").mkdir()
    vice = Machine(os.environ.get("X64SC", "x64sc"), request.param, "chess", where / "run", where / "chess.d64")
    vice.model = request.param
    try:
        vice.ready()
        yield vice
    finally:
        vice.close()


class ViceGame(Game):
    def __init__(self, machine):
        """A new one by White, a human, against the computer, whatever the test before has left."""
        self.machine = machine
        self.wait(lambda: re.search("TO MOVE|WINS|DRAW", self.look()[STATE]), "the game")
        machine.type(DELETE * 5)
        for side, key, player in ((chess.WHITE, WHITE, "HUMAN"), (chess.BLACK, BLACK, "COMPUTER")):
            if self.panel(PLAYER[side]) != player:
                machine.type(key)
                self.wait(lambda: self.panel(PLAYER[side]) == player, player)
        def begun():
            return not self.panel(LAST) and self.look()[PROMPT].strip() == READY

        machine.type(NEW)
        self.wait(lambda: begun() or self.look()[MESSAGE].strip() == SURE, "a new game")
        if not begun():
            machine.type(NEW)
            self.wait(begun, "a new game")
        machine.type("A")                               # a letter shows that the key before it is done with
        self.prompt(READY + " A")
        machine.type(DELETE)
        self.prompt(READY)
        super().__init__(machine)

    def picture(self, name):
        PICTURES.mkdir(parents=True, exist_ok=True)
        for _ in range(3):                              # what the VIC has drawn is a frame behind
            self.machine.go_on()
        path = PICTURES / f"{name}-{self.machine.model}.png"
        path.unlink(missing_ok=True)
        self.machine.ask(f'screenshot "{path}" 2')
        assert path.exists()


@pytest.fixture
def game(machine):
    return ViceGame(machine)


def test_restore_does_nothing(game):
    game.machine.restore_is_off()
