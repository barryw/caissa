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
    # Of two en passant captures one is pinned: on a file, a diagonal, and the capturers' rank,
    # which the one that stays still blocks.
    "4r1k1/8/8/2PpP3/8/8/8/4K3 w - d6 0 1",
    "6k1/8/1b6/2PpP3/3K4/8/8/8 w - d6 0 1",
    "6k1/6b1/8/2PpP3/3K4/8/8/8 w - d6 0 1",
    "6k1/8/8/r1PpP2K/8/8/8/8 w - d6 0 1",
    "6k1/8/8/K1PpP2r/8/8/8/8 w - d6 0 1",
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
        calls = re.search(rf"^{name} +([\d.]+)", result.stdout, re.M)
        assert calls and float(calls[1]) > 0, name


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


def test_a_missing_routine_is_reported(image, tmp_path):
    (tmp_path / "positions").write_text(POSITIONS[0] + "\n")
    copy = altered(image, tmp_path, symbols(image)["image_start"], 0)
    text = copy.with_suffix(".sym").read_text()
    for names, status in ((ROUTINES[2:3], 0), (ROUTINES, 1)):
        copy.with_suffix(".sym").write_text(
            re.sub(rf" ({'|'.join(names)})$", r" \1x", text, flags=re.M))
        result = shadow(copy, tmp_path / "positions", 50)
        assert result.returncode == status, result.stderr
        for name in ROUTINES:
            assert (f"{name}: not in the image" in result.stdout) == (name in names)
    assert "nothing was checked" in result.stderr


# Code put behind a label, the routine it spoils, and what is said of it.
FAULTS = [
    ("king_safe", "sta mv_code", "move_legal", "in mv_code+0"),
    ("king_safe", "sta history+5", "move_legal", "in history+5"),
    ("king_safe", "sta storage_from+5", "move_legal", "in storage_from+5"),
    ("king_safe", "sta nodes", "move_legal", "in nodes+0"),
    ("king_safe", "sta node_arrays+9", "move_legal", "in node_arrays+9"),
    ("king_safe", "sta eval_scratch", "move_legal", "in eval_scratch+0"),
    ("king_safe", "sta JOINED+9", "move_legal", "in JOINED+9"),
    ("king_safe", "inc walk_step", "move_legal", "in walk_step+0"),
    ("king_safe", "sta check_jump_w+1", "move_legal", "in check_jump_w+1"),
    ("king_safe", "sta 0xCFFF", "move_legal", "(cfff)"),
    ("in_check", "stx mv_from\nsty mv_to", "in_check", "in mv_from+0"),
    ("in_check", "cli", "in_check", "I or D changed"),
    ("in_check", "sed", "in_check", "I or D changed"),
    ("in_check", "txa\nbeq 9f\nclc\nrts\n9:", "in_check", ""),              # needs X = 0
    ("in_check", "bcc 8f\nbvs 9f\nclc\nrts\n8: bvc 9f\nclc\nrts\n9:", "in_check", ""),  # C = V
    ("in_check", "lda scratch\nbmi 9f\nclc\nrts\n9:", "in_check", ""),      # what was left there
    ("square_attacked", "inx", "square_attacked", "Y is not the square"),
]


def test_a_routine_that_breaks_its_contract_is_noticed(image, tmp_path):
    (tmp_path / "positions").write_text("\n".join(POSITIONS[:3]) + "\n")

    def run(i):
        label, code, routine, _ = FAULTS[i]
        source, built = tmp_path / f"source{i}", tmp_path / f"built{i}"
        shutil.copytree(CORE / "6502", source)
        built.mkdir()
        for name in ("gen_tables", "tables.s"):
            shutil.copy2(image.parent / name, built)
        text = (source / "attack.s").read_text()
        assert text.count(f"\n{label}:") == 1
        (source / "attack.s").write_text(text.replace(f"\n{label}:", f"\n{label}:\n{code}\n"))
        made = make("core-image", f"ASM={source}", f"IMAGE={built}")
        assert made.returncode == 0, made.stdout + made.stderr
        return shadow(built / "core", tmp_path / "positions", 200)
    with ThreadPoolExecutor(8) as pool:
        results = list(pool.map(run, range(len(FAULTS))))
    for (label, code, routine, what), result in zip(FAULTS, results):
        assert result.returncode == 1, code
        assert f"{routine} is wrong in " in result.stderr and what in result.stderr, \
            (code, result.stderr)
        if label == "king_safe":            # the move at fault is named, not the last one
            fen, move = re.search(r" in (.*?): (\w+): ", result.stderr).groups()
            board = chess.Board(fen)
            assert board.piece_type_at(chess.parse_square(move[:2])) == chess.KING, result.stderr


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
