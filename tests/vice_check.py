#!/usr/bin/env python3
"""Runs the two example hosts of the 6502 core in VICE, for PAL and for NTSC, outside `make test`.

    python3 tests/vice_check.py [--x64sc PATH]      or X64SC=PATH; a quarter of a minute

It needs VICE with the C64 ROMs, c1541 and petcat of VICE, and mos-c64-clang of the llvm-mos SDK
(CC64=PATH, NM=PATH of an llvm-nm). VICE runs with its saved settings; PATH may also be a script that calls it with
-default or with other ROMs. Each host is started from a disk as a user would, and everything it finds is
compared with what the model says of the same positions. It ends with an error at the first difference."""
import argparse
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import chess

from exact import ask
from test_embed import code
from test_shadow import BUILD, ROOT, make

sys.path.insert(0, str(ROOT / "tools/match"))
from vice_colossus import _Monitor      # noqa: E402

HOSTS = BUILD / "hosts.d64"
MODEL = ROOT / "build/curve/model"
BASE, TABLE = 0x2000, 0x9000
SEARCH = BASE + 0x15
BEST, DEPTH_DONE, STOPPED, TROUBLE = (BASE + 0x40 + place for place in (19, 27, 34, 36))
ZERO_PAGE = 0x02, 89                    # the core's; what a host has there must come back
SCREEN, COLOURS = 0x0400, 0xD800
HALF_MOVES, TAKEN_BACK, NODES, JIFFIES = 10, 3, 100, 300        # as in example.c
RESULT = struct.Struct("<HhLB")         # its struct result: move, score, nodes, depth
AFTER = struct.Struct("<BHHHH")         # what follows them: how many; jiffies, frames and callback calls
                                        # of the timed search; jiffies from the key to the end
# Cycles of a frame and between two interrupts of the KERNAL, whose timer counts from $4025 or $4295 to 0.
TIMING = {"pal": (312 * 63, 0x4025 + 1), "ntsc": (263 * 65, 0x4295 + 1)}
LIMIT = 300                             # seconds for any wait


class Vice:
    """x64sc with a disk, reached through its monitor. While the monitor has the word, the C64 stands still."""

    def __init__(self, x64sc, model, program, directory, hosts=HOSTS):
        disk = Path(directory) / "disk.d64"
        shutil.copy(hosts, disk)
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.process = subprocess.Popen(
            [x64sc, f"-{model}", "-drive8type", "1541", "-remotemonitor", "-remotemonitoraddress",
             f"ip4://127.0.0.1:{port}", "-keepmonopen", "-jamaction", "1", "-warp", "+sound",
             "-autostart", f"{disk}:{program}"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        try:
            self.monitor = _Monitor("127.0.0.1", port, 60, 5)
        except BaseException:
            self.close()
            raise

    def close(self):
        """Ends the whole process group: x64sc may be a script, and VICE and its display the script's children."""
        for end in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(self.process.pid, end)
            except (ProcessLookupError, PermissionError):       # macOS says this of a group that has ended
                break
            time.sleep(1)
        self.process.wait(20)

    def read(self, address, count):
        for _ in range(5):
            text = self.monitor.cmd(f"m {address:04x} {address + count - 1:04x}")
            data = [int(h, 16) for line in re.findall(r"C:[0-9a-f]{4}((?: +[0-9a-f]{2}\b)+)", text)
                    for h in line.split()[:16]]
            if text.lstrip(">").startswith(f"C:{address:04x}") and len(data) >= count:
                return bytes(data[:count])
            self.monitor.sync_prompt()          # that was the answer to something before
        raise AssertionError(f"the monitor does not show {address:04x}: {text}")

    def word(self, address):
        return int.from_bytes(self.read(address, 2), "little")

    def screen(self):
        """25 lines, with one blank where there are several."""
        text = "".join(chr(c + 64) if c < 32 else chr(c) if c < 64 else "?" for c in
                       (b & 0x7F for b in self.read(SCREEN, 1000)))
        return [" ".join(text[n:n + 40].split()) for n in range(0, 1000, 40)]

    def run_to(self, address):
        """Goes on until the C64 is about to execute what is there. Returns the clock."""
        self.monitor.sync_prompt()
        self.monitor.cmd(f"break exec {address:04x}")
        self.monitor.sock.sendall(b"x\n")
        text, end = "", time.monotonic() + LIMIT
        while not (stop := re.search(rf"^\.C:{address:04x} .* (\d+)\s*$", text, re.M)):
            assert self.process.poll() is None, "VICE is gone"
            assert time.monotonic() < end, f"{address:04x} is not reached: {text}\n" + "\n".join(self.screen())
            text += self.monitor.wait_prompt(5)
        self.monitor.sync_prompt()
        self.monitor.cmd("delete")
        return int(stop[1])

    def colours(self):
        return bytes(b & 0x0F for b in self.read(COLOURS, 1000))        # the other bits are not there

    def wait_for(self, what, true):
        end = time.monotonic() + LIMIT
        while not true():
            assert self.process.poll() is None, "VICE is gone"
            shown = "\n".join(self.screen())
            assert time.monotonic() < end and "THE CORE REFUSES" not in shown, f"{what} does not come:\n{shown}"
            self.monitor.resume()
            time.sleep(0.05)
            self.monitor.sync_prompt()

    def wait_for_text(self, text):
        self.wait_for(text, lambda: any(line.startswith(text) for line in self.screen()))

    def type(self, text):
        self.monitor.cmd(f"keybuf {text}")

    def restore_is_off(self):
        """RESTORE goes by the vector at $0318: to an RTI, or it would leave the core half-way."""
        at = self.word(0x0318)
        assert self.read(at, 1) == b"\x40", f"RESTORE is not off during a search: it goes to {at:04x}"

    def time_search(self, restore_off=True):
        """From the JSR of the next call of search to its RTS. The host has its zero page back after it."""
        began = self.run_to(SEARCH)
        if restore_off:
            self.restore_is_off()
        registers = self.monitor.cmd("r").splitlines()
        sp = int(registers[1].split()[4], 16)
        back = self.word(0x101 + sp) + 1
        before = self.read(*ZERO_PAGE)
        cycles = self.run_to(back) - began + 6
        assert self.read(*ZERO_PAGE) == before, "the zero page has changed"
        return cycles

    def basic_works(self):
        """It calculates with the zero page that the core has used."""
        self.type("print 355/113\\x0d")
        self.wait_for_text("3.14159292")


def played(moves):
    board = chess.Board()
    for move in moves:
        board.push_uci(move)
    return board


def result(answer, moves):
    """The model's answer as a host has it."""
    _, move, _, score, _, nodes, _, depth, *_ = answer.split()
    return int(code(played(moves).parse_uci(move)), 16), int(score), int(nodes), int(depth)


def game():
    """The model plays both sides with the limit of the hosts: the lines of the protocol, and the moves."""
    lines, moves = ["new"], []
    for _ in range(HALF_MOVES):
        lines += ["position startpos" + " moves " * bool(moves) + " ".join(moves), f"go nodes {NODES}"]
        moves.append(ask([MODEL], lines)[-1].split()[1])
    return lines, moves


def line_of(move, found):
    """As both hosts print it."""
    return f"{move.upper()} {found[1]} {found[2]} {found[3]}"


def check_c(x64sc, model, directory):
    names = dict(reversed(line.split()[::2]) for line in
                 subprocess.run([os.environ.get("NM", "llvm-nm"), BUILD / "example.prg.elf"], check=True,
                                capture_output=True, text=True).stdout.splitlines())
    vice = Vice(x64sc, model, "example", directory)
    try:
        vice.run_to(int(names["_start"], 16))
        vice.monitor.cmd(f"> {COLOURS + 40:04x} 02 05 07")          # or all of it has one colour
        text, colours = vice.screen(), vice.colours()
        assert colours[40:43] == b"\2\5\7"
        vectors = vice.read(0x0314, 6)              # IRQ, BRK, NMI
        cycles = vice.time_search()
        vice.wait_for_text("PRESS A KEY TO END THE SEARCH")
        # In the middle of it, as the reports show.
        vice.wait_for("depth 3", lambda: vice.read(DEPTH_DONE, 1)[0] >= 3)
        reported = vice.read(DEPTH_DONE, 1)[0]
        vice.restore_is_off()
        vice.type("x")
        vice.wait_for_text("PRESS A KEY TO LEAVE")
        count = HALF_MOVES + 3
        data = vice.read(int(names["report"], 16), count * RESULT.size + AFTER.size)
        found = [RESULT.unpack_from(data, i * RESULT.size) for i in range(count)]
        done, jiffies, frames, calls, late = AFTER.unpack_from(data, count * RESULT.size)
        shown = vice.screen()
        stopped, trouble = vice.read(STOPPED, 1)[0], vice.read(TROUBLE, 1)[0]
        vice.type("x")
        vice.wait_for("the end", lambda: vice.screen().count("READY.") > text.count("READY."))
        left, left_colours = vice.screen(), vice.colours()
        assert vice.read(0x0314, 6) == vectors, "a vector is still the host's"
        vice.basic_works()
    finally:
        vice.close()

    # The searches of the game, and the one that the time ended: the core of the simulator, ended by the same call
    # of the callback, gives the same answer, and the model beside it too.
    lines, moves = game()
    assert done == count, f"{done} results"
    right = [result(answer, moves[:i]) for i, answer in enumerate(ask([MODEL], lines))]
    lines += [f"position startpos moves {' '.join(moves)}", f"go calls {calls}"]
    timed = ask([BUILD / "core_sim", BUILD / "core", "--beside"], lines)[-1]
    right.append(result(timed, moves))
    assert found[:HALF_MOVES + 1] == right, f"{found}\n{right}"
    frame, tick = TIMING[model]
    assert JIFFIES <= jiffies <= JIFFIES + 10, f"{jiffies} jiffies"
    assert abs(frames - jiffies * tick / frame) < 2, f"{frames} frames in {jiffies} jiffies"
    # The one that the key ended.
    board, (move, _, nodes, depth) = played(moves), found[HALF_MOVES + 1]
    assert move in [int(code(m), 16) for m in board.legal_moves], f"{move:04x} is not legal"
    assert nodes > NODES and depth >= reported and late <= 8 and stopped == trouble == 0
    # And the one after the moves taken back: the model in a new game that is so long.
    kept = moves[:-TAKEN_BACK]
    again = result(ask([MODEL], ["new", f"position startpos moves {' '.join(kept)}", f"go nodes {NODES}"])[0], kept)
    assert found[-1] == again, f"{found[-1]} {again}"
    # Every result is on the screen, and then the screen is as it was.
    names = [*moves, *(next(m.uci() for m in p.legal_moves if int(code(m), 16) == f[0]) for p, f in
                       zip((board, board, played(kept)), found[HALF_MOVES:]))]
    for name, one in zip(names, found):
        assert any(line.endswith(line_of(name, one)) for line in shown), f"{name} {one} is not in\n" + "\n".join(shown)
    was = [n for n, line in enumerate(text) if line]
    assert was and [left[n] for n in was] == [text[n] for n in was], "\n".join(left)
    new = [line for n, line in enumerate(left) if line and n not in was]
    assert new == ["LOADING THE CORE", "READY."], "\n".join(left)
    assert left_colours[:40 * (max(was) + 1)] == colours[:40 * (max(was) + 1)], "the colours have changed"
    return (f"{model} example.c: {count} searches, {HALF_MOVES + 2} with the model's move, score, nodes and depth; "
            f"{JIFFIES} jiffies took {jiffies}, with {frames} frames, {found[HALF_MOVES][2]} nodes, {calls} calls of "
            f"the callback; ended by a key after {nodes} nodes, {late} jiffies later"), cycles


def check_basic(x64sc, model, directory):
    vice = Vice(x64sc, model, "basic", directory)
    try:
        cycles = vice.time_search()
        vice.wait_for_text("BASIC PLAYS ")
        vice.wait_for("the end", lambda: vice.screen().count("READY.") == 3)     # of LOAD too
        found = RESULT.unpack(vice.read(BEST, RESULT.size))
        shown = vice.screen()
        assert vice.word(0x0318) == 0xFE47, "RESTORE is still off"
        vice.basic_works()
        # The same search with no screen and no interrupt: nothing but the core takes cycles. Before init the table is
        # filled as the simulator's is, for init leaves old bytes there, and the time depends on them.
        vice.type("poke53265,11:poke56333,127:sys8192:sys8213:poke56333,129:poke53265,27\\x0d")
        vice.run_to(BASE)
        vice.monitor.cmd(f"fill {TABLE:04x} {TABLE + 0xFFF:04x} aa")
        alone = vice.time_search(restore_off=False)     # typed, not by the host
        assert RESULT.unpack(vice.read(BEST, RESULT.size)) == found
    finally:
        vice.close()
    lines = ["new", "position startpos", f"go nodes {NODES}"]
    answer = ask([MODEL], lines)[0]
    right = result(answer, [])
    assert found == right, f"{found} {right}"
    assert f"BASIC PLAYS {line_of(answer.split()[1], right)}" in shown, "\n".join(shown)
    simulator = int(ask([BUILD / "core_sim", BUILD / "core"], lines)[0].split()[9])
    assert alone == simulator, f"{alone} cycles without screen and interrupts, {simulator} in the simulator"
    return (f"{model} example.bas: the model's move, score, nodes and depth; the search without screen and interrupts "
            f"{alone} cycles, the simulator {simulator}"), cycles


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--x64sc", default=os.environ.get("X64SC", "x64sc"))
    x64sc = parser.parse_args().x64sc
    made = make("image", "build/6502/core_sim", "build/curve/model", "hosts")
    if made.returncode:
        sys.exit(made.stdout + made.stderr)
    with tempfile.TemporaryDirectory() as directory, ThreadPoolExecutor() as pool:
        jobs = []
        for check in (check_c, check_basic):
            for model in TIMING:
                where = Path(directory) / f"{check.__name__}-{model}"
                where.mkdir()
                jobs.append(pool.submit(check, x64sc, model, where))
        for job in jobs:
            said, cycles = job.result()
            print(f"{said}. The first search took {cycles} cycles.")
    assert len(jobs) == 4
    print("both hosts, PAL and NTSC: no difference")


if __name__ == "__main__":
    main()
