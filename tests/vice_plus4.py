"""The engine of the C64 on a Plus/4, PAL and NTSC, in xplus4 of VICE: `make test-plus4`. platforms/plus4/smoke.a lets it
think about some positions; move, score, nodes and depth have to be those of the simulator, and the rest of the memory as
it was. XPLUS4= may be a script that calls it with other ROMs."""
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import time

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


@pytest.mark.parametrize("model", ["plus4pal", "plus4ntsc"])
def test_it_answers_as_the_simulator_does(model):
    lines = [line for fen, depth in positions() for line in ("new", f"position fen {fen}", f"go depth {depth}")]
    right = ask([BUILD / "core_sim", BUILD / "core"], lines)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    vice = subprocess.Popen(
        [os.environ.get("XPLUS4", "xplus4"), "-default", "-model", model, "-remotemonitor", "-remotemonitoraddress",
         f"ip4://127.0.0.1:{port}", "-keepmonopen", "-jamaction", "1", "-warp", "+sound", "-autostartprgmode", "1",
         "-autostart", str(PROGRAM)],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    try:
        monitor = _Monitor("127.0.0.1", port, 60, 5)

        def read(address, count):
            text = monitor.cmd(f"m {address:04x} {address + count - 1:04x}")
            return bytes(int(h, 16) for line in re.findall(r"C:[0-9a-f]{4}((?: +[0-9a-f]{2}\b)+)", text)
                         for h in line.split()[:16])[:count]

        def screen():
            codes = b"".join(read(SCREEN + n, 40) for n in range(0, 1000, 40))
            return "".join(chr(c + 64) if c < 32 else chr(c) if c < 64 else "?" for c in (b & 0x7F for b in codes))

        end = time.monotonic() + 300
        while not re.search(r"CAISSA (RUNS|FAILS).*READY\.", shown := screen()):        # and BASIC goes on
            assert vice.poll() is None and time.monotonic() < end, \
                f"it does not finish: {read(SUMMARY, 4).hex()} {monitor.cmd('r')}\n" + \
                "\n".join(shown[n:n + 40] for n in range(0, 1000, 40))
            monitor.resume()
            time.sleep(0.5)
            monitor.sync_prompt()
        finished, wrong, stack, count = read(SUMMARY, 4)
        results = [RESULT.unpack(read(RESULTS + 16 * n, RESULT.size)) for n in range(count)]
    finally:
        for sign in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(vice.pid, sign)
            except (ProcessLookupError, PermissionError):
                break
            time.sleep(1)
        vice.wait(20)
    print(model, "stack", stack, *results, sep="\n")
    assert finished == 0xA5 and wrong == 0 and 0 < stack <= 60 and count == len(right)
    said = [f"move {move(best)} score {score} nodes {nodes} depth {depth}" if status == 0 else
            "move 0000 score 0 nodes 0 depth 0" if status == GAME_IS_OVER else f"status {status}"
            for status, best, score, nodes, depth, _, _ in results]
    assert said == [re.sub(r"^(move \S{4})q", r"\1", line.split(" cycles")[0]) for line in right]    # 0 is a queen, or none
    assert all(kept for *_, kept in results)
