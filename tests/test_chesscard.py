"""The Final ChessCard as an opponent: its processor, what the C64 says to it, and the engine around both.

The program ROM belongs to TASC and is not in the repository. Most tests run a small one of our own, made below; those
with the real one need CHESSCARD_ROMS and are skipped without it."""
import ctypes
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

import chess
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/match"))
import chesscard  # noqa: E402
import engines  # noqa: E402

FRAME = 312 * 63            # cycles of a PAL C64


class Registers(ctypes.Structure):
    _fields_ = [("cycles", ctypes.c_uint64), ("pc", ctypes.c_uint16),
                *((name, ctypes.c_uint8) for name in "axysp"), ("nmi", ctypes.c_bool)]


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    """The simulator and the library with its processor alone."""
    folder = tmp_path_factory.mktemp("chesscard")
    cc = [os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror"]
    subprocess.run([*cc, str(ROOT / "tools/match/chesscard.c"), "-o", str(folder / "chesscard")], check=True)
    subprocess.run([*cc, "-shared", "-fPIC", str(ROOT / "tests/flat65.c"), "-o", str(folder / "flat65.so")], check=True)
    subprocess.run([*cc, "-DROCKWELL", "-shared", "-fPIC", str(ROOT / "tests/flat65.c"), "-o", str(folder / "rockwell.so")], check=True)
    return folder


def runner(path):
    library = ctypes.CDLL(str(path))
    library.registers.restype = ctypes.POINTER(Registers)
    memory = (ctypes.c_uint8 * 65536).in_dll(library, "mem")
    r = library.registers().contents

    def run(code, steps=1, at=0x1000, memory_at=(), **start):
        """Registers after so many instructions; those not given are 0, S is FF."""
        ctypes.memset(memory, 0, 65536)
        for address, value in ((at + i, b) for i, b in enumerate(bytes.fromhex(code))):
            memory[address] = value
        for address, value in memory_at:
            memory[address] = value
        r.cycles, r.pc, r.nmi, r.s = 0, at, False, 0xFF
        for name in "axyp":
            setattr(r, name, 0)
        for name, value in start.items():
            setattr(r, name, value)
        for _ in range(steps):
            library.step()
        return r

    run.memory = memory
    return run


@pytest.fixture(scope="module")
def cpu(built):
    return runner(built / "flat65.so")


@pytest.fixture(scope="module")
def rockwell(built):
    """The same with the bit instructions, as the 65C02 of a Mephisto has them."""
    return runner(built / "rockwell.so")


# (code, registers before, cycles): from the data sheet of the G65SC02. Where a 6502 differs it says so.
@pytest.mark.parametrize("code,before,cycles", [
    ("a920", {}, 2), ("a520", {}, 3), ("b520", {}, 4), ("ad0020", {}, 4), ("b220", {}, 5), ("a120", {}, 6),
    ("bdf020", {"x": 0x0F}, 4), ("bdf020", {"x": 0x10}, 5),
    ("b9f020", {"y": 0x0F}, 4), ("b9f020", {"y": 0x10}, 5),
    ("9df020", {"x": 0x0F}, 5), ("9df020", {"x": 0x10}, 5), ("9120", {"y": 1}, 6),
    ("1ef020", {"x": 0x0F}, 6), ("1ef020", {"x": 0x10}, 7),     # 7 always on a 6502
    ("fef020", {"x": 0x0F}, 7), ("fef020", {"x": 0x10}, 7),
    ("6d0020", {}, 4), ("6d0020", {"p": 8}, 5), ("e920", {"p": 8}, 3),  # one more in decimal mode
    ("6c0020", {}, 6),                                          # 5 on a 6502
    ("7c0020", {}, 6), ("4c0020", {}, 3), ("200020", {}, 6), ("60", {}, 6), ("40", {}, 6), ("00", {}, 7),
    ("8010", {}, 3), ("80f0", {}, 4), ("d010", {}, 3), ("d010", {"p": 2}, 2), ("d0f0", {}, 4),
    ("da", {}, 3), ("fa", {}, 4), ("1a", {}, 2), ("6420", {}, 3), ("9c0020", {}, 4), ("9e0020", {}, 5),
    ("0420", {}, 5), ("1c0020", {}, 6), ("8920", {}, 2),
])
def test_cycles_of_an_instruction(cpu, code, before, cycles):
    assert cpu(code, **before).cycles == cycles


def test_what_a_65c02_does_otherwise_than_a_6502(cpu):
    # JMP (20FF) takes the high byte from 2100, not from 2000
    assert cpu("6cff20", memory_at=[(0x20FF, 0x34), (0x2100, 0x12), (0x2000, 0x99)]).pc == 0x1234
    r = cpu("6901", a=0x99, p=8)                    # 99 + 1 in decimal: 0, and Z tells it
    assert (r.a, r.p & 0x83) == (0, 0x03)
    r = cpu("00", p=8, memory_at=[(0xFFFE, 0x00), (0xFFFF, 0x30)])
    assert r.pc == 0x3000 and not r.p & 8           # BRK ends decimal mode
    r = cpu("89c0", a=1, p=0)
    assert r.p & 0xC2 == 2                          # BIT # leaves N and V
    # BBR, RMB, WAI and STP are of other makers: here they do nothing
    for code in ("0f", "07", "cb", "db"):
        assert cpu(code).pc == 0x1001


@pytest.mark.parametrize("flags", [0x00, 0xCB])
@pytest.mark.parametrize("bit", range(8))
def test_rockwell_bits(rockwell, bit, flags):
    value = 0xA5
    for code, after in ((0x07 + 16 * bit, value & ~(1 << bit)), (0x87 + 16 * bit, value | 1 << bit)):   # RMB, SMB
        r = rockwell(f"{code:02x}40", memory_at=[(0x40, value)], p=flags)
        assert (rockwell.memory[0x40], r.pc, r.cycles, r.p, r.a) == (after, 0x1002, 5, flags, 0)
    is_set = bool(value & 1 << bit)
    for code, taken in ((0x0F + 16 * bit, not is_set), (0x8F + 16 * bit, is_set)):                      # BBR, BBS
        for at, offset, to, cycles in ((0x1000, "10", 0x1013, 6), (0x1000, "80", 0x0F83, 7)):
            r = rockwell(f"{code:02x}40{offset}", at=at, memory_at=[(0x40, value)], p=flags)
            assert (r.pc, r.cycles) == ((to, cycles) if taken else (at + 3, 5))
            assert (rockwell.memory[0x40], r.p) == (value, flags)


def test_the_cards_processor_has_no_bit_instructions(cpu):
    for code in range(0x07, 0x100, 8):      # RMB, BBR, SMB and BBS by turns
        r = cpu(f"{code:02x}4010", memory_at=[(0x40, 0xA5)])
        assert (cpu.memory[0x40], r.pc, r.cycles) == (0xA5, 0x1001, 1)


def test_nmi_is_served_once_and_comes_back(cpu):
    vector = [(0xFFFA, 0x00), (0xFFFB, 0x30), (0x3000, 0x40)]
    r = cpu("eaea", steps=1, nmi=True, p=9, memory_at=vector)
    assert (r.pc, r.cycles, r.s, r.p & 0x0D) == (0x3000, 7, 0xFC, 0x05)
    r = cpu("eaea", steps=3, nmi=True, p=9, memory_at=vector)
    assert (r.pc, r.cycles, r.s, r.p & 0x0D) == (0x1001, 7 + 6 + 2, 0xFF, 0x09)


def assemble(text, at=0x8000):
    """Just what the program below needs: labels, and operands as #n, a, a,x."""
    codes = {"lda": {"#": 0xA9, "a": 0xAD, "x": 0xBD}, "sta": {"a": 0x8D, "x": 0x9D}, "ldx": {"#": 0xA2, "a": 0xAE},
             "stx": {"a": 0x8E}, "cmp": {"#": 0xC9}, "and": {"#": 0x29}, "ora": {"a": 0x0D}, "eor": {"#": 0x49},
             "dec": {"a": 0xCE}, "inc": {"a": 0xEE}, "stz": {"a": 0x9C}, "jsr": {"a": 0x20}, "jmp": {"a": 0x4C},
             "tax": 0xAA, "txa": 0x8A, "pha": 0x48, "lsr": 0x4A, "pla": 0x68, "phx": 0xDA, "plx": 0xFA,
             "rts": 0x60, "rti": 0x40, "txs": 0x9A, "beq": "r", "bne": "r", "bra": "r"}
    branches = {"beq": 0xF0, "bne": 0xD0, "bra": 0x80}
    labels = {}
    for _ in range(2):
        out = bytearray()
        for line in text.split("\n"):
            label, word, operand = re.fullmatch(r"(?:(\w+):)?\s*(\w+)?\s*([^;\s]*)\s*(?:;.*)?", line).groups()
            if label:
                labels[label] = at + len(out)
            if not word:
                continue
            code = codes[word]
            number = operand.removeprefix("#").removesuffix(",x")
            is_number = re.fullmatch(r"[0-9a-f]*", number)      # no label here can be read as one
            value = int(number or "0", 16) if is_number else labels.get(number, 0)
            if isinstance(code, int):
                out.append(code)
            elif code == "r":
                out += bytes([branches[word], (value - (at + len(out) + 2)) & 0xFF])
            elif operand[0] == "#":
                out += bytes([code["#"], value & 0xFF])
            else:
                out += bytes([code["x" if operand.endswith(",x") else "a"]]) + value.to_bytes(2, "little")
    return bytes(out), labels


# A program for the card that speaks as the real one does, and answers a move with the same move of the other side
# after half as many clocks as it was given seconds. Its report tells what it has heard.
PROGRAM = """
start:  ldx #ff
        txs
        lda refused     ; 18: state after a move, 0 if it is refused
        sta 18
wait:   bra wait
nmi:    pha
        phx
        lda 7f00
        cmp #fd
        beq clock
        ldx 10          ; 10: an event is being read
        bne give
        ldx 11          ; 11: bytes of the command to come
        bne byte
        cmp #ff
        beq poll
        sta 12          ; 12: the command
        tax
        lda lengths,x
        sta 11
        bne nothing
        jsr done
        bra nothing
byte:   sta 20,x        ; 21 on: its bytes, the first is the last to come
        dec 11
        bne nothing
        jsr done
nothing: lda #0
        bra send
give:   tax
        bne one
        stz 10
        bra nothing
one:    lda 40,x        ; 41 on: the event
        bra send
poll:   lda 19          ; 19: polls before the event is told
        beq ready
        dec 19
        bra nothing
ready:  lda 13          ; 13: the event to tell
        beq nothing
        stz 13
        sta 10
send:   and #7f
        ora 14          ; 14: bit 7 of the next answer
        sta 7f00
        lda 14
        eor #80
        sta 14
        plx
        pla
        rti
clock:  lda 15          ; 15: seconds to think
        beq out
        dec 15
        bne out
        lda #7
        sta 13
        ldx 21
        lda mirror,x
        sta 42
        ldx 22
        lda mirror,x
        sta 43
        lda #1
        sta 41
        lda 16          ; 16: moves played by command 0a, or the board, and the longest time go into the depth
        ora 25
        ora 26
        sta 55
        lda 17          ; 17: the settings go into the fraction
        sta 52
        lda #20
        sta 53
out:    plx
        pla
        rti
done:   lda 12
        cmp #13
        bne not13
        lda 21
        sta 17
        rts
not13:  cmp #0a
        bne not0a
        inc 16
taken:  ldx #late
        stx 19
        lda 18
        sta 41
        lda #8
        sta 13
        rts
not0a:  cmp #0b
        bne not0b
        lda 59          ; black's piece on a8 without its bit 7, White's on a1 and the side go into the depth
        lsr
        ora 21
        ora 61
        sta 16
        jmp taken
not0b:  cmp #0d
        beq think
        cmp #14
        bne quiet
        jsr taken
        lda 18          ; a draw, 4 and more: takes the move and does not think about it
        and #4
        bne quiet
think:  lda 23          ; half of what it may take
        lsr
        sta 15
quiet:  rts
"""


def our_rom(folder, taken=1, late=0):
    program = PROGRAM.replace("#late", f"#{late}")
    code, labels = assemble(program + "refused: ")
    refused = 0x8000 + len(code)
    lengths = {0x01: 2, 0x0A: 2, 0x0B: 65, 0x0D: 6, 0x13: 1, 0x14: 6}
    table = bytes([taken]) + bytes(lengths.get(i, 0) for i in range(256))
    mirror = bytearray(range(256))
    for rank in range(8):
        for file in range(8):
            mirror[22 + 10 * rank + file] = 22 + 10 * (7 - rank) + file
    # the labels of the tables are known only now
    code, labels = assemble(program.replace("refused ", f"{refused:x} ").replace("lengths,", f"{refused + 1:x},")
                            .replace("mirror,", f"{refused + 257:x},"))
    rom = bytearray(0x8000)
    body = code + table + mirror
    rom[:len(body)] = body
    rom[0x7FFA:0x7FFC] = labels["nmi"].to_bytes(2, "little")
    rom[0x7FFC:0x7FFE] = labels["start"].to_bytes(2, "little")
    path = folder / f"rom{taken}{late or ''}.bin"
    path.write_bytes(rom)
    return path


def tell(built, rom, *lines):
    return subprocess.run([str(built / "chesscard"), str(rom)], input="\n".join(lines) + "\n", timeout=60,
                          capture_output=True, text=True).stdout.splitlines()


def test_a_game_over_the_mailbox(built, tmp_path):
    rom = our_rom(tmp_path)
    first, second = tell(built, rom, "new", "position startpos moves g1f3 g8f6 e2e4", "go seconds 24",
                         "position startpos moves g1f3 g8f6 e2e4 e7e5 d2d4", "go seconds 24 pause 7")
    # 3 moves played without thinking; book off, "easy mode" and the report on: 46; at most four times the seconds, 96
    assert re.fullmatch(r"move e7e5 cycles \d+ score 54 depth 99 state 1", first)
    # the move and the order to think are one command later
    assert re.fullmatch(r"move d7d5 cycles \d+ score 54 depth 99 state 1", second)
    for line, seconds in ((first, 12), (second, 12)):
        cycles = int(line.split()[3])
        assert cycles % FRAME == 0
        # from between two clocks to the poll after the last one
        assert (seconds - 1) * 50 * FRAME <= cycles <= (seconds * 50 + 10) * FRAME


@pytest.mark.parametrize("seconds,longest", [(24, 96), (65, 4), (180, 208 & 0x7F), (300, 0x04 | 0xB0 & 0x7F)])
def test_the_longest_time_is_the_c64s_with_its_mistake(built, tmp_path, seconds, longest):
    # four times each byte, without the carry: seen in MAME, where 77 s went with 52, 180 would with 208, 335 with 1084
    said, = tell(built, our_rom(tmp_path), "new", "position startpos moves e2e4", f"go seconds {seconds}")
    assert f" depth {longest | 1} " in said


def test_the_pause_moves_the_clock_against_the_search(built, tmp_path):
    rom = our_rom(tmp_path)
    times = {int(tell(built, rom, "new", "position startpos moves e2e4", f"go seconds 3 pause {n}")[0].split()[3])
             for n in range(0, 50, 5)}
    assert len(times) > 3 and max(times) - min(times) <= 50 * FRAME


@pytest.mark.parametrize("taken,first", [(1, "move e7e5 "), (0, "error the card refuses a move")])
def test_a_card_may_be_late_to_tell_of_a_move(built, tmp_path, taken, first):
    said = tell(built, our_rom(tmp_path, taken, late=2), "new", "position startpos moves e2e4", "go seconds 8",
                "position startpos moves e2e4 e7e5 d2d4", "go seconds 8")
    assert said[0].startswith(first)
    assert taken == 0 or said[1].startswith("move d7d5 ")


def test_a_draw_by_the_cards_own_count_is_played_on(built, tmp_path):
    # 5 comes for a board seen three times, 6 at 99 half-moves without a pawn move or a capture
    first, second = tell(built, our_rom(tmp_path, taken=5), "new", "position startpos moves e2e4", "go seconds 24",
                         "position startpos moves e2e4 e7e5 d2d4", "go seconds 24")
    # one move told by itself: it was never set up anew, and the second was not told twice
    assert first.startswith("move e7e5 ") and " depth 97 " in first
    assert second.startswith("move d7d5 ") and " depth 97 " in second


def test_a_game_too_long_for_the_card_goes_on_from_a_board(built, tmp_path):
    rom, board = our_rom(tmp_path), "board r3k3/8/8/8/4P3/8/8/R3K3 w"
    moves = "g1f3 g8f6 f3g1 f6g8 " * 80
    def go(n, more="", seconds=8):
        return ["new", "position startpos moves " + " ".join(moves.split()[:n]), f"go seconds {seconds} pause 0 {more}"]
    said, = tell(built, rom, *go(249))
    assert f" depth {249 & 0x7F | 32} " in said                 # told move by move
    # a rook of White is 4, of Black 84, White to move 1: 71, then the moves since, and 32 s at most
    since, = tell(built, rom, *go(250, f"{board} 247"))
    now, = tell(built, rom, *go(250, f"{board} 249"))
    assert " depth 106 " in since and " depth 104 " in now
    assert since.split()[3] == now.split()[3]                   # setting up is not counted as thinking
    for wrong in ("", f"{board} 0", f"{board} 251"):
        assert tell(built, rom, *go(250, wrong)) == ["error the card has no room for more moves"]
    assert "go seconds" in tell(built, rom, *go(250, board))[0]


@pytest.mark.parametrize("moves,ply", [
    ("", 0),
    ("e2e4 e7e5", 1),                                   # one move at least: the card looks at what the last one took
    ("g1f3 g8f6 h1g1 a7a6 g1h1 a6a5", 2),               # a king at home: from before the rook left its corner,
    ("g1f3 g8f6 h1g1 a7a6 g1h1 a6a5 h1g1 a5a4", 6),     # for the last time
    ("g1f3 g8f6 h1g1 a7a6 g1h1 a6a5 a2a3 h8g8", 2),
    ("e2e4 e7e5 e1e2 a7a6 e2e1 a6a5", 4),               # or while the king was away
    ("e2e4 e7e5 e1e2 e8e7 a2a3 a7a6", 5),
    ("a2a4 e7e6 h2h3 e8e7 h3h4 e7e8 h4h5", 5),
    ("a2a4 b8c6 h2h3 a8b8 h3h4 b8a8", 3),
    # A rook taken in its corner: the card does not see that the right is gone, so nothing is sought for it,
    ("b2b3 g7g6 e2e4 f8g7 e4e5 g7e5 a2a3 e5a1 h2h3 h7h6", 9),
    # but if it had left the corner before, the card has seen that.
    ("b2b3 g7g6 a2a4 f8g7 a1a2 a7a6 a2a1 b7b6 d2d4 g7d4 h2h3 d4a1 h3h4 h7h6", 4),
    ("e2e4 a7a6 e4e5 d7d5", 3),                         # a capture en passant: from before the pawn's move
    ("e2e4 a7a6 e4e5 d7d5 a2a3", 3),
])
def test_a_board_from_which_the_card_knows_who_may_castle(engine, moves, ply):
    engine.new_game(moves.split())
    board = chess.Board()
    for move in moves.split()[:ply]:
        board.push_uci(move)
    placement, side = board.fen().split()[:2]
    assert engine._sound_board() == f"{placement} {side} {ply}"


def test_a_new_game_is_a_new_card(built, tmp_path):
    lines = ["new", "position startpos moves e2e4", "go seconds 3"]
    once = tell(built, our_rom(tmp_path), *lines)
    assert tell(built, our_rom(tmp_path), *lines, "position startpos moves e2e4 e7e5 d2d4", "go seconds 2",
                *lines)[2:] == once


@pytest.mark.parametrize("move,answer", [("a7b8q", "a2b1"), ("a7b8r", "a2b2"), ("a7b8b", "a2b3"), ("a7b8n", "a2b4")])
def test_how_a_promotion_is_told(built, tmp_path, move, answer):
    # seen from the C64's program in MAME: b8 is 5D, for a rook 53, a bishop 49, a knight 3F
    assert tell(built, our_rom(tmp_path), "new", f"position startpos moves {move}",
                "go seconds 2")[0].split()[1] == answer


@pytest.mark.parametrize("lines,why", [
    (["go seconds 3"], "new first"), (["new", "go seconds 0"], "seconds"), (["new", "go"], "seconds"),
    (["new", "position fen x"], "start"), (["new", "position startpos moves e2e9", "go seconds 3"], "no such move"),
    (["new", "position startpos moves e2e4", "go seconds 2", "position startpos moves d2d4 e7e5 e2e4"], "another game"),
    (["new", "position startpos moves e2e4", "go seconds 2", "position startpos"], "shorter game"),
])
def test_what_is_wrong_is_said(built, tmp_path, lines, why):
    last = tell(built, our_rom(tmp_path), *lines)[-1]
    assert last.startswith("error ") and why in last


def test_a_card_that_refuses_or_hangs_ends_the_program(built, tmp_path):
    game = ["new", "position startpos moves e2e4", "go seconds 3"]
    assert tell(built, our_rom(tmp_path, taken=0), *game) == ["error the card refuses a move"]
    # 2 is a move that gives check
    assert tell(built, our_rom(tmp_path, taken=2), *game)[0].startswith("move e7e5 ")
    dead = tmp_path / "dead.bin"
    dead.write_bytes(b"\x80\xfe" * 0x3FFD + bytes([0, 0x80] * 3))       # BRA to itself, all vectors at $8000
    assert tell(built, dead, *game) == ["error the card does not answer"]


@pytest.fixture
def engine(built, tmp_path, monkeypatch):
    rom = our_rom(tmp_path)
    monkeypatch.setattr(chesscard, "SIMULATOR", built / "chesscard")
    monkeypatch.setattr(chesscard, "BROMS", {"1.5": hashlib.sha1(rom.read_bytes()).hexdigest(), "3.6": "0" * 40})
    monkeypatch.setenv("CHESSCARD_ROMS", str(tmp_path))
    made = engines.make_engine("chesscard:3:1.5")
    yield made
    made.close()


def test_the_engine_plays(engine, tmp_path):
    engine.new_game(["e2e4", "e7e5", "g1f3"])
    move, cost = engine.go()
    assert move.uci() == "g8f6" and engine.board.peek() == move
    engine.push("f1c4", 14_000_000)
    assert engine.go()[0].uci() == "f8c5"
    assert len(engine.answers) == 2 and engine.answers[0].startswith(f"move g8f6 cycles {cost} ")
    assert engine.unit == "cycles" and "1.5" in engine.settings
    assert Path(engine.binary) == tmp_path / "rom1.bin"
    engine.new_game(["d2d4"])
    assert engine.answers == [] and engine.go()[0].uci() == "d7d5"


def test_a_pause_as_long_as_the_opponents_last_part_of_a_second(engine, monkeypatch):
    sent = []
    engine.new_game(["e2e4"])
    send = engine._send
    monkeypatch.setattr(engine, "_send", lambda line: (sent.append(line), send(line)))
    engine.go()
    engine.push("d2d4", (3 * 50 + 7) * FRAME)
    engine.go()
    assert [line for line in sent if line.startswith("go")] == [
        "go seconds 3 pause 0 board rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w 0",
        "go seconds 3 pause 7 board rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w 2"]


def test_the_credit_as_the_c64_sent_it_in_mame():
    """Ten games: the level, the seconds that the opponent and the card had left over after the opening, who moved first
    then, the seconds that the opponent used for each move, and those that the C64 then sent the card to aim at."""
    searches = 0
    for line in (ROOT / "tests/chesscard_credit.txt").read_text().splitlines():
        game, level, saved, cards, first, *rest = line.split()
        used, sent = ([int(n) for n in part.split()] for part in " ".join(rest).removeprefix("used").split("sent"))
        credit = chesscard.Credit(int(level), int(saved), int(cards))
        aims = [credit.aim] if first == "card" else []
        for seconds in used:
            credit.moved(seconds)
            aims.append(credit.aim)
        assert sent and sent == aims[:len(sent)], game
        searches += len(sent)
    assert searches == 439


def test_the_credit_never_falls_under_nothing():
    credit = chesscard.Credit(15, 10, 0)
    credit.moved(100)
    assert credit.aim == 16
    credit.moved(0)
    assert credit.aim == 15
    credit.moved(0)
    assert credit.aim == 16


def test_the_engine_with_credit(engine, monkeypatch):
    made = engines.make_engine("chesscard:24:1.5:credit")
    sent = []
    try:
        for opening, moves in ((["e2e4", "e7e5", "d2d4"], ["g1f3", "b1c3", "f1c4"]),
                               (["e2e4", "e7e5", "g1f3", "d7d5"], ["b8c6", "c8g4"])):
            made.new_game(opening)
            send = type(made)._send
            monkeypatch.setattr(made, "_send", lambda line: (sent.append(line), send(made, line)))
            made.go()
            for move, seconds in zip(moves, (8, 100, 0)):
                made.push(move, seconds * 50 * FRAME)
                made.go()
        aims = [int(line.split()[2]) for line in sent if line.startswith("go")]
        # A move of the opening is worth 24 s; an eighth of what is left over comes on top. The first search is started
        # by the "move" key: it goes by the card's own clock, with one move of the opening and not two.
        assert aims == [24 + 24 // 8, 24 + 48 // 8, 24 + 64 // 8, 24, 24 + 48 // 8, 24 + 48 // 8, 24 + 64 // 8]
        assert [int(a.split()[-1]) for a in made.answers] == aims[-3:] and " asked 30" in made.answers[0]
        assert "credit" in made.settings
    finally:
        made.close()


def test_the_credit_counts_the_ticks_of_one_clock(engine, monkeypatch):
    """The C64's seconds go on through both sides' moves: 0.6 s of ours are a second or none."""
    made = engines.make_engine("chesscard:24:1.5:credit")
    used = []
    monkeypatch.setattr(chesscard.Credit, "moved", lambda self, seconds: used.append(seconds))
    made.new_game(["e2e4", "e7e5"])
    monkeypatch.setattr(engines.ModelEngine, "_search", lambda self: (next(replies), 20 * FRAME))
    replies = iter(("a7a6", "a6a5"))
    for move in ("d2d4", "d4d5", "g1f3"):
        made.push(move, 30 * FRAME)     # from 0 to 30, from 50 to 80, from 100 to 130
        if move != "g1f3":
            made.go()
    assert used == [0, 0, 0]
    made.new_game(["e2e4", "e7e5"])
    made.push("d2d4", 60 * FRAME)       # from 0 to 60
    replies = iter(("a7a6",))
    made.go()
    made.push("d4d5", 30 * FRAME)       # from 80 to 110
    assert used[3:] == [1, 1]


def test_a_level_too_long_for_credit(engine):
    # 150 moves of the opponent in 300 half-moves, none of which took any time: the simulator takes 9999 s
    credit = chesscard.Credit(506, 506 * 150, 0)
    credit.moved(0)
    assert credit.aim <= 9999 < 507 + 507 * 150 // 8
    engines.make_engine("chesscard:506:1.5:credit").close()
    engines.make_engine("chesscard:507:1.5").close()
    with pytest.raises(ValueError, match="507.*credit"):
        engines.make_engine("chesscard:507:1.5:credit")


def test_without_credit_nothing_changes(engine):
    engine.new_game(["e2e4"])
    engine.go()
    engine.push("d2d4", 0)
    engine.go()
    assert engine.limit.startswith("seconds 3 ") and "asked" not in engine.answers[-1]
    assert "credit" not in engine.settings
    with pytest.raises(ValueError, match="credit"):
        engines.make_engine("chesscard:3:1.5:more")


def test_the_piece_of_a_promotion(engine):
    engine.board = chess.Board("4k3/8/8/8/8/8/p5K1/1N6 b - - 0 1")
    assert [engine._with_piece(m) for m in ("a2b1", "a2b2", "a2b3", "a2b4", "a2a4", "e8e7")] == [
        "a2b1q", "a2b1r", "a2b1b", "a2b1n", "a2a1n", "e8e7"]
    engine.board = chess.Board("4k3/P7/8/8/8/8/6K1/8 w - - 0 1")
    assert [engine._with_piece(m) for m in ("a7a8", "a7a5", "g2g3")] == ["a7a8q", "a7a8n", "g2g3"]


def test_only_from_the_start(engine):
    with pytest.raises(ValueError, match="initial position"):
        engine.new_game([], "4k3/8/8/8/8/8/8/4K2R w - - 0 1")


def test_missing_roms_are_told_before_play(engine, tmp_path, monkeypatch):
    with pytest.raises(FileNotFoundError, match="BROM 3.6.*CHESSCARD_ROMS"):
        engines.make_engine("chesscard:3:3.6")
    for wrong in ("chesscard:3:9.9", "chesscard:0:1.5", "chesscard:x"):
        with pytest.raises(ValueError):
            engines.make_engine(wrong)
    monkeypatch.setattr(chesscard, "SIMULATOR", tmp_path / "none")
    with pytest.raises(FileNotFoundError, match="make build/chesscard"):
        engines.make_engine("chesscard:3:1.5")
    monkeypatch.delenv("CHESSCARD_ROMS")
    with pytest.raises(FileNotFoundError, match="CHESSCARD_ROMS"):
        engines.make_engine("chesscard:3:1.5")


def has_roms():
    try:
        return [chesscard.find_rom(version) for version in chesscard.BROMS]
    except FileNotFoundError:
        return []


real_roms = pytest.mark.skipif(not has_roms(), reason="no ROMs of The Final ChessCard in CHESSCARD_ROMS")


@real_roms
def test_the_real_card_as_it_answers_in_mame(built, monkeypatch):
    monkeypatch.setattr(chesscard, "SIMULATOR", built / "chesscard")
    # The first is what the whole cartridge gave in MAME too. A book would answer at once with depth 0.
    for brom, said in (("1.5", "move e7e6 cycles 15941016 score -21 depth 5 state 1"),
                       ("3.6", "move e7e6 cycles 17710056 score -12 depth 5 state 1")):
        card = engines.make_engine(f"chesscard:15:{brom}")
        try:
            card.new_game(["e2e4"])
            card.go()
            assert card.answers == [said]
            card.push("d2d4")
            assert card.go()[0] in card.board.move_stack
        finally:
            card.close()


@real_roms
@pytest.mark.parametrize("brom", ["1.5", "3.6"])
@pytest.mark.parametrize("opening,shuffle", [
    # The board comes three times, the first time with the right to castle: a draw for the card, not for the referee.
    ("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 d2d3 g8f6 c2c3 d7d6", "h1g1 a8b8 g1h1 b8a8"),
    ("d2d4 d7d5 b1c3 g8f6 c1f4 e7e6 d1d3 f8e7", "a1b1 h8g8 b1a1 g8h8"),
    ("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 d2d3 g8f6 c2c3 d7d6", "e1f1 a8b8 f1e1 b8a8"),
    ("e2e4 e7e5 g1f3 g8f6 f1c4 f8c5 d2d3 d7d6 c2c3", "h8g8 b1d2 g8h8 d2b1"),
])
def test_the_real_card_does_not_castle_without_the_right(built, monkeypatch, brom, opening, shuffle):
    monkeypatch.setattr(chesscard, "SIMULATOR", built / "chesscard")
    card = engines.make_engine(f"chesscard:15:{brom}")
    try:
        card.new_game(opening.split() + 2 * shuffle.split())
        assert not card.board.is_repetition(3)
        assert card.go()[0] == card.board.peek()        # only a legal move gets there
    finally:
        card.close()


@real_roms
@pytest.mark.parametrize("brom", ["1.5", "3.6"])
@pytest.mark.parametrize("opening,shuffle,ply", [
    ("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 d2d3 g8f6 c2c3 d7d6", "h1g1 a8b8 g1h1 b8a8", 246),
    ("e2e4 e7e5 g1f3 g8f6 f1c4 f8c5 d2d3 d7d6 c2c3", "h8g8 b1d2 g8h8 d2b1", 249),
])
def test_the_real_card_goes_on_from_a_board(built, monkeypatch, brom, opening, shuffle, ply):
    """Set up as it stands, the board would let the card castle, though the rook has been away; and it does."""
    monkeypatch.setattr(chesscard, "SIMULATOR", built / "chesscard")
    card = engines.make_engine(f"chesscard:15:{brom}")
    try:
        moves = opening.split() + 61 * shuffle.split()
        card.new_game(moves[:ply + 4])
        assert len(card.board.move_stack) >= 250 and card._sound_board().endswith(f" {ply}")
        for _ in range(3):
            assert card.go()[0] == card.board.peek()        # only a legal move gets there
            card.push(next(iter(card.board.legal_moves)).uci())
    finally:
        card.close()
