"""The 6502 core, routine by routine: each gives the model's answer in the model's own
searches, a wrong one is noticed, and an image that breaks a memory limit does not link."""
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor

import chess
import pytest

from test_timing import CORE

BUILD = CORE / "build/6502"
POSITIONS = (CORE / "6502/timing/positions.txt").read_text().splitlines()
ROUTINES = ("move_legal", "in_check_after", "in_check", "square_attacked")


# What games seldom show; each is also searched with the colours exchanged.
RARE = [
    "4r1k1/8/8/2PpP3/8/8/8/4K3 w - d6 0 1",         # of two en passant captures one is pinned
    "6k1/8/8/2PpP3/4K3/8/8/8 w - d6 0 1",           # en passant takes the checker
    "6k1/8/4K3/3pP3/8/8/8/8 w - d6 0 1",            # a king steps to the en passant square
    "b5k1/8/8/3pP3/8/8/6K1/8 w - d6 0 1",           # check from behind the pawn's path
    "r3k2r/8/8/8/2b5/8/8/R3K2R w KQkq - 0 1",       # castling through check, and out of none
    "r3k2r/8/8/8/8/8/4r3/R3K2R w KQkq - 0 1",       # castling out of check
    "5k2/8/8/8/8/8/8/4K2R w K - 0 1",               # castling gives check
    "n1n1k3/1P6/8/8/8/8/3p4/3NK2R w K - 0 1",      # promotions
    "8/P7/8/k7/8/8/8/7K w - - 0 1",                 # a pawn checks along its own file
    "4k3/8/8/8/4N3/8/8/3KR3 w - - 0 1",             # double check
    "4r1k1/8/8/8/8/5n2/4B3/4K3 w - - 0 1",          # a pinned piece could take the checker
    "3rkr2/8/8/8/3q4/8/1n6/3K4 w - - 0 1",
    "7q/8/8/8/8/8/1N6/K3k3 w - - 0 1",              # pins from the far end of every line
    "q7/5k2/8/8/8/8/6N1/7K w - - 0 1",
    "8/8/8/8/8/8/7k/KB5r w - - 0 1",
    "8/8/8/8/8/8/k7/r5BK w - - 0 1",
    "r7/8/8/8/8/8/N7/K3k3 w - - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
]


def make(*arguments):
    return subprocess.run(["make", "-s", "-C", str(CORE), "EVAL=net8", *map(str, arguments)],
                          capture_output=True, text=True)


def shadow(image, positions, nodes):
    return subprocess.run([BUILD / "shadow", image, positions, str(nodes)],
                          capture_output=True, text=True)


@pytest.fixture(scope="module")
def image():
    made = make("core-image", "build/6502/shadow")
    assert made.returncode == 0, made.stdout + made.stderr
    return BUILD / "core"


def symbols(image):
    lines = image.with_suffix(".sym").read_text().splitlines()
    return {line.split()[2]: int(line.split()[0], 16) for line in lines}


def altered(image, where, address, change):
    """A copy of the image with one byte changed."""
    program = bytearray(image.with_suffix(".bin").read_bytes())
    program[address - symbols(image)["image_start"]] ^= change
    (where / "core.bin").write_bytes(program)
    shutil.copy(image.with_suffix(".sym"), where / "core.sym")
    return where / "core"


def test_every_routine_does_what_the_model_does(image, tmp_path):
    rare = [f"fen {b.fen(en_passant='fen')}" for fen in RARE
            for b in (chess.Board(fen), chess.Board(fen).mirror())]
    (tmp_path / "positions").write_text("\n".join(POSITIONS[::5] + rare) + "\n")
    result = shadow(image, tmp_path / "positions", 200)
    assert result.returncode == 0, result.stderr
    assert f"{40 + len(rare)} positions" in result.stdout
    for name in ROUTINES:
        assert f"\n{name} " in "\n" + result.stdout


@pytest.mark.parametrize("table,offset,change,routine", [
    ("JOINED", 0x78 + 0x0E, 0x01, "in_check_after"),    # one of a knight's jumps
    ("JOINED", 0x78 - 0x10, 0xE0, "move_legal"),        # one square down
    ("SEEN_ORTHO", 12, 0xE0, "move_legal"),             # a black rook no longer pins
])
def test_a_wrong_table_is_noticed(image, tmp_path, table, offset, change, routine):
    (tmp_path / "positions").write_text("\n".join(POSITIONS[:20]) + "\n")
    wrong = altered(image, tmp_path, symbols(image)[table] + offset, change)
    result = shadow(wrong, tmp_path / "positions", 200)
    assert result.returncode == 1
    assert re.search(rf"{routine} is wrong in [\w/]+ [wb] .*: ", result.stderr), result.stderr


def builds(where, image, cases):
    """What make says to each of these, side by side. The tables are the same for all."""
    def build(i):
        directory = where / str(i)
        directory.mkdir()
        for name in ("gen_tables", "tables.s"):
            shutil.copy2(image.parent / name, directory)
        made = make("core-image", f"IMAGE={directory}", *cases[i])
        assert made.returncode != 0 and not (directory / "core.bin").exists(), cases[i]
        return made.stdout + made.stderr
    with ThreadPoolExecutor(8) as pool:
        return list(pool.map(build, range(len(cases))))


def test_a_wrong_configuration_does_not_link(image, tmp_path):
    cases = [
        ("BASE=0x5000", "evaluation data touches $A000-$BFFF or $D000-$FFFF"),
        ("BASE=0x7000", "code touches $A000-$BFFF or $D000-$FFFF"),
        ("WORK=0x9800", "working memory touches $A000-$BFFF or $D000-$FFFF"),
        ("WORK=0xD000", "working memory touches $A000-$BFFF or $D000-$FFFF"),
        ("TT=0xC800", "transposition table touches $A000-$BFFF or $D000-$FFFF"),
        ("TT_KB=3", "TT_KB must be 0, 2 or 4"),
        ("WORK=0x8080", "BASE, WORK and TT must begin a page"),
        ("ZP=0xA1", "zero page ends after $FF"),
        ("ZP=0x00", "zero page must begin at $02 or later"),
        ("STORAGE_MOVES=700", "working memory exceeds 4096 bytes"),
        ("STORAGE_MOVES=320", "STORAGE_MOVES must be over 320"),
        ("BOOK=1", "BOOK=1 needs the opening book"),
    ]
    for (variable, message), said in zip(cases, builds(tmp_path, image,
                                                       [[variable] for variable, _ in cases])):
        assert message in said, variable


def test_a_region_over_its_limit_does_not_link(image, tmp_path):
    cases = [
        ("attack.s", ".space 14336", "code and fixed tables exceed 14336 bytes"),
        ("attack.s", '.section .eval,"a"\n.space 8193', "evaluation data exceeds 8192 bytes"),
        ("attack.s", "beq move_legal", "R_MOS_PCREL_8 out of range"),
        ("layout.inc", "zp one_more, 1\nzp and_more, 32", "zero page exceeds 96 bytes"),
    ]
    variables = []
    for i, (file, line, _) in enumerate(cases):
        source = tmp_path / f"source{i}"
        shutil.copytree(CORE / "6502", source)
        text = (source / file).read_text()
        if file == "layout.inc":
            end = "; end of zero page\n"
            assert end in text
            text = text.replace(end, line + "\n" + end)
        else:
            text += line + "\n"
        (source / file).write_text(text)
        variables.append([f"ASM={source}"])
    for (_, line, message), said in zip(cases, builds(tmp_path, image, variables)):
        assert message in said, line


def test_the_image_can_be_placed_elsewhere(tmp_path):
    """Other addresses, the same answers."""
    made = make("core-image", f"IMAGE={tmp_path}", "BASE=0x4000", "WORK=0xC000", "TT=0x1000",
                "TT_KB=2", "ZP=0x90", "STORAGE_MOVES=448")
    assert made.returncode == 0, made.stdout + made.stderr
    (tmp_path / "positions").write_text("\n".join(POSITIONS[:4]) + "\n")
    result = shadow(tmp_path / "core", tmp_path / "positions", 200)
    assert result.returncode == 0, result.stderr
