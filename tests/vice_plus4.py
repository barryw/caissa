"""The engine of the C64 on a Plus/4, PAL and NTSC, in xplus4 of VICE: `make test-plus4`. platforms/plus4/smoke.a lets it
think about some positions; move, score, nodes and depth have to be those of the simulator, and the rest of the memory as
it was. XPLUS4= may be a script that calls it with other ROMs."""
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time

import chess
import pytest

from exact import ask
from test_shadow import BUILD, ROOT

sys.path.insert(0, str(ROOT / "tools/match"))
from vice_colossus import _Monitor      # noqa: E402

PROGRAM, SOURCE = ROOT / "build/plus4/smoke.prg", ROOT / "platforms/plus4/smoke.a"
SCREEN, SUMMARY, RESULTS = 0x0C00, 0x1DF0, 0x1E00
GAME_IS_OVER = 6                        # what hint says where there is no move
RESULT = struct.Struct("<BHhLBBB")      # status, best, score, nodes, depth, why, game kept


def positions():
    text = SOURCE.read_text()
    depths = re.search(r"^depths: !byte (.*)", text, re.M)[1].split(",")
    return list(zip(re.findall(r'^fen\d+: +\+fen "(.*?)"', text, re.M), map(int, depths), strict=True))


def move(code):
    if not code:
        return "0000"
    start, to = code & 0xFF, code >> 8
    return "".join("abcdefgh"[square & 7] + "12345678"[square >> 4 & 7] for square in (start, to)) \
        + {0x00: "", 0x08: "r", 0x80: "b", 0x88: "n"}[to & 0x88]


def test_the_image_in_the_program_is_that_of_the_c64():
    program, image = PROGRAM.read_bytes(), (BUILD / "core.bin").read_bytes()
    assert program[:2] == b"\x01\x10" and program[2 + 0x2000 - 0x1001:] == image


class Plus4:
    """xplus4, reached through its monitor. While the monitor has the word, the machine stands still."""

    def __init__(self, model, program):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.process = subprocess.Popen(
            [os.environ.get("XPLUS4", "xplus4"), "-default", "-model", model, "-drive8type", "1541", "-remotemonitor", "-remotemonitoraddress",
             f"ip4://127.0.0.1:{port}", "-keepmonopen", "-jamaction", "1", "-warp", "+sound", "-autostartprgmode", "1",
             "-autostart", str(program)],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        try:
            self.monitor = _Monitor("127.0.0.1", port, 60, 5)
        except BaseException:
            self.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        for sign in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(self.process.pid, sign)
            except (ProcessLookupError, PermissionError):
                break
            time.sleep(1)
        self.process.wait(20)

    def read(self, address, count):
        for _ in range(5):
            text = self.monitor.cmd(f"m {address:04x} {address + count - 1:04x}")
            data = [int(h, 16) for line in re.findall(r"C:[0-9a-f]{4}((?: +[0-9a-f]{2}\b)+)", text) for h in line.split()[:16]]
            if text.lstrip(">").startswith(f"C:{address:04x}") and len(data) >= count:
                return bytes(data[:count])
            self.monitor.sync_prompt()          # that was the answer to something before
        raise AssertionError(f"the monitor does not show {address:04x}: {text}")

    def write(self, address, *data):
        self.monitor.cmd(f"> {address:04x} " + " ".join(f"{b:02x}" for b in data))

    def screen(self):
        """25 lines."""
        text = "".join(chr(c + 64) if c < 32 else chr(c) if c < 64 else "?" for c in (b & 0x7F for b in self.read(SCREEN, 1000)))
        return [text[n:n + 40].rstrip() for n in range(0, 1000, 40)]

    def wait(self, what, true, pause=0.05):
        end = time.monotonic() + 120
        while not true():
            assert self.process.poll() is None and time.monotonic() < end, \
                f"{what} does not come: {self.monitor.cmd('r')}\n" + "\n".join(self.screen())
            self.monitor.resume()
            time.sleep(pause)
            self.monitor.sync_prompt()

    def run_to(self, address):
        """Goes on until the processor is about to execute what is there. Returns the clock."""
        self.monitor.sync_prompt()
        self.monitor.cmd(f"break exec {address:04x}")
        self.monitor.sock.sendall(b"x\n")
        text, end = "", time.monotonic() + 60
        while not (stop := re.search(rf"^\.C:{address:04x} .* (\d+)\s*$", text, re.M)):
            assert self.process.poll() is None and time.monotonic() < end, f"{address:04x} is not reached: {text}"
            text += self.monitor.wait_prompt(5)
        self.monitor.sync_prompt()
        self.monitor.cmd("delete")
        return int(stop[1])


@pytest.mark.parametrize("model", ["plus4pal", "plus4ntsc"])
def test_it_answers_as_the_simulator_does(model):
    lines = [line for fen, depth in positions() for line in ("new", f"position fen {fen}", f"go depth {depth}")]
    right = ask([BUILD / "core_sim", BUILD / "core"], lines)
    with Plus4(model, PROGRAM) as plus4:
        plus4.wait("the end", lambda: re.search(r"CAISSA (RUNS|FAILS).*READY\.", "".join(plus4.screen())), 0.5)  # BASIC goes on
        finished, wrong, stack, count = plus4.read(SUMMARY, 4)
        results = [RESULT.unpack(plus4.read(RESULTS + 16 * n, RESULT.size)) for n in range(count)]
    print(model, "stack", stack, *results, sep="\n")
    assert finished == 0xA5 and wrong == 0 and 0 < stack <= 60 and count == len(right)
    said = [f"move {move(best)} score {score} nodes {nodes} depth {depth}" if status == 0 else
            "move 0000 score 0 nodes 0 depth 0" if status == GAME_IS_OVER else f"status {status}"
            for status, best, score, nodes, depth, _, _ in results]
    assert said == [re.sub(r"^(move \S{4})q", r"\1", line.split(" cycles")[0]) for line in right]    # 0 is a queen, or none
    assert all(kept for *_, kept in results)


# ---- the game ----

GAME, LABELS = ROOT / "build/plus4/caissa.d64", ROOT / "build/plus4/chess.labels"
SECOND = {"plus4pal": 1773448, "plus4ntsc": 1789772}    # cycles of the TED
F1, F3, F5, F7, F2, F4, F6, F8 = map(chr, range(0x85, 0x8D))


class Game(Plus4):
    def __init__(self, model, directory):
        disk = directory / "game.d64"
        shutil.copy(GAME, disk)
        super().__init__(model, f"{disk}:chess")
        self.at = {name: int(value, 16) for name, value in re.findall(r"^\s*(\w+)(?:\+\d)?\s*= \$(\w+)", LABELS.read_text(), re.M)}
        Plus4.wait(self, "the game", lambda: self.row(13) == "WHITE TO MOVE")

    def byte(self, name, offset=0):
        return self.read(self.at[name] + offset, 1)[0]

    def number(self):
        return int.from_bytes(self.read(self.at["caissa_number"], 2), "little")

    def row(self, row):
        return self.screen()[row]

    def wait(self, what, true, pause=0.05):
        """In warp the ten minutes of the clocks would soon be over: they begin again."""
        def ready():
            if true():
                return True
            self.write(self.at["clock"], *2 * (36000).to_bytes(2, "little"))
            return False
        super().wait(what, ready, pause)

    def type(self, keys):
        """Into the buffer of the KERNAL."""
        for n in range(0, len(keys), 8):
            self.wait("room for keys", lambda: not self.read(0xEF, 1)[0])
            part = keys[n:n + 8]
            self.write(0x0527, *map(ord, part))
            self.write(0xEF, len(part))

    def shown(self):
        pieces = {}
        for rank, line in enumerate(self.read(SCREEN + 40 * n, 9) for n in range(1, 9)):
            for file, c in enumerate(line[1:]):
                if c != ord("."):
                    letter = chr((c & 0x7F) + 64)
                    pieces[chess.square(file, 7 - rank)] = chess.Piece.from_symbol(letter if c < 128 else letter.lower())
        return pieces

    def play(self, board, text):
        board.push_uci(text)
        self.type(text[:4].upper() + "\r")
        if len(text) == 5:
            self.wait("the question", lambda: self.row(14).startswith("WHICH PIECE"))
            self.type(text[4].upper())
        self.wait(text, lambda: self.number() == len(board.move_stack) and self.shown() == board.piece_map())


@pytest.fixture(params=["plus4pal", "plus4ntsc"])
def game(request, tmp_path):
    with Game(request.param, tmp_path) as game:
        game.second = SECOND[request.param]
        yield game


def test_people_play_and_take_back_and_save(game):
    """Castling, en passant and promotions, and what is no move; back again; and the same game from the disk."""
    game.type(F4)                       # F4: Black is a person
    game.wait("two people", lambda: game.row(18).startswith("PP"))
    board, line = chess.Board(), "e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 h7h5 f1e2 h5h4 e1g1 h4h3 d6c7 h3g2 c7b8n g2f1q".split()
    for text in line:
        game.play(board, text)
    assert game.row(14) == "CHECK"
    game.type("E2E4\r")
    game.wait("a refusal", lambda: game.row(14) == "NOT A MOVE")
    game.type(F6)
    game.run_to(game.at["person"])                      # the loop comes there once after each command
    assert game.row(14) == "NOT A MOVE"                 # and the disk did not complain
    for _ in range(5):
        game.type(F3)
        board.pop()
        game.wait("back", lambda: game.number() == len(board.move_stack) and game.shown() == board.piece_map())
    game.type(F5)
    game.wait("a new game", lambda: game.number() == 0 and game.shown() == chess.Board().piece_map())
    game.type(F8)
    for text in line[len(board.move_stack):]:
        board.push_uci(text)
    game.wait("the game from the disk", lambda: game.number() == len(line) and game.shown() == board.piece_map())
    game.wait("whose turn", lambda: game.row(14) == "CHECK")


def test_the_computer_keeps_its_time(game):
    """5 seconds by the clock of the machine, and its clock on the screen of the game runs as fast."""
    game.type("E2E4\r")
    began = game.run_to(game.at["caissa_go"])
    left = int.from_bytes(game.read(game.at["clock"] + 2, 2), "little")
    ended = game.run_to(game.at["moved"])
    used = left - int.from_bytes(game.read(game.at["clock"] + 2, 2), "little")
    seconds = (ended - began) / game.second
    print(f"{seconds:.2f} s, {used} jiffies, depth {game.byte('caissa_depth_done')}")
    assert 4.9 < seconds < 5.2 and abs(used / 60 / seconds - 1) < 0.015 and game.byte("caissa_why") == 4


def test_keys_while_it_thinks(game):
    """SPACE: the move at once. A function key as the KERNAL has it, and a hint; and it resigns for the person."""
    game.type("+E2E4\r")                                # 30 seconds
    began = game.run_to(game.at["caissa_go"])
    game.run_to(game.at["info"])                        # a depth is done
    game.type(" ")
    ended = game.run_to(game.at["moved"])
    assert (ended - began) / game.second < 25 and game.byte("caissa_why") == 3
    game.wait("the move", lambda: game.number() == 2)
    game.type("++")                                     # one half-move deep
    game.wait("the level", lambda: game.row(18).startswith("PC 1"))
    assert game.read(0x0567, 1) == F1.encode("latin1") and game.read(0x055F, 1) == b"\1"
    game.write(0x055E, 0)                               # so the KERNAL notes that F1 has been pressed
    game.write(0x055D, 1)
    game.wait("a hint", lambda: re.fullmatch(r"[A-H][1-8][A-H][1-8]", game.row(15)))
    game.type(F7)
    game.wait("the end", lambda: game.row(14) == "RESIGNED" and game.row(13) == "BLACK WINS")
