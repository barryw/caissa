"""The 6502 core, routine by routine: each gives the model's answer in the model's own
searches and in random games, and together they count the moves of known positions. A wrong one
is noticed, and an image that breaks a memory limit does not link.

The environment variable EVAL says which engine these tests are for, as it does to make: curve or classic."""
import json
import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from random import Random

import chess
import pytest

from test_perft import ROOT, POSITIONS as PERFT

EVAL = os.environ.get("EVAL", "curve")
CLASSIC = EVAL == "classic"
MADE = "build/classic/6502" if CLASSIC else "build/6502"        # where make puts the engine and the simulators
BUILD = ROOT / MADE
MODEL = ROOT / f"build/{EVAL}/model"
EVALUATION, EVALUATION_STATE = ("evaluate_terms", "pawns") if CLASSIC else ("evaluate_net", "acc_high")
of_the_network = pytest.mark.skipif(CLASSIC, reason="the network's")
POSITIONS = (ROOT / "tests/positions.txt").read_text().splitlines()
ROUTINES = ("move_legal", "in_check_after", "in_check", "gen_captures",
            "gen_quiets", "make", "unmake", "make_null", "unmake_null", "is_repetition",
            EVALUATION, "move_pseudo_legal", "is_quiet", "exchange_ok", "take_best_capture",
            "wins_too_little", "find_best_quiet", "add_history", "halve_history", "table_find",
            "table_read", "table_store", "evaluate", "has_room", "has_piece", "fifty_out_of_reach")
OUTSIDE_SEARCH = ("attack_scan", "commit", "eval_reset")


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
    "4k3/2p5/8/3pP3/8/8/8/4K3 w - d6 0 1",          # en passant and taken back: a fair exchange
    "r3k2r/8/8/8/2b5/8/8/R3K2R w KQkq - 0 1",       # castling through check, and out of none
    "r3k2r/8/8/8/8/8/4r3/R3K2R w KQkq - 0 1",       # castling out of check
    "rn2k2r/8/8/8/8/8/8/RN2K2R w KQkq - 0 1",       # only the rook's way is blocked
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
    "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1",      # 218 moves
    # The last piece in the list, queen and pawn; a queen in the middle takes every way.
    "k7/8/8/8/8/8/6K1/1N1BQ2Q w - - 0 1",
    "4k3/8/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1",
    "k7/8/1n1p1p2/8/1p1Q1p2/8/1p1n1p2/7K w - - 0 1",
    "k7/8/2p1p3/1p3p2/3N4/1p3p2/2p1p3/7K w - - 0 1",            # and a knight every jump
    "k7/8/8/2ppp3/2pKp3/2ppp3/8/8 w - - 0 1",
    "n3k2n/8/8/8/8/8/2K5/Q6Q w - - 0 1",            # captures seven squares away
    "R6n/n6R/8/8/2K1k3/8/8/8 w - - 0 1",
    # Captures down to the first rank from the corner of the second.
    "7k/8/8/8/8/8/R2N3K/n4n2 w - - 0 1",
    "7k/8/8/8/8/8/B7/1n5K w - - 0 1",
    "7k/8/8/8/8/8/K7/n7 w - - 0 1",
    "7k/8/8/4K3/3n4/8/8/8 w - - 0 1",
    # One side alone sees the files exchanged: castling; en passant, promotions, and a king that crosses the
    # middle.
    "1k6/8/8/8/8/8/8/R3K2R w KQ - 0 1",
    "1k6/6P1/8/2PpP3/8/8/8/4K3 w - d6 0 1",
    *(fen for fen, _ in PERFT),
    "1Q1r1BnK/PPPPPPPP/R1N2rnb/3N3R/8/6k1/pppppppp/1bq1B3 w - - 0 1",   # promotions fill the log
]
RARE_LINES = [f"fen {b.fen(en_passant='fen')}" for fen in RARE
              for b in (chess.Board(fen), chess.Board(fen).mirror())]


# The squares on a line with each square or within two steps of it.
NEAR = [[to for to in chess.SQUARES if to != square
         and (chess.ray(square, to) or chess.square_distance(square, to) < 3)]
        for square in chess.SQUARES]
MOST_MOVES = "fen R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1"      # 218


# Where it matters which of two equal pieces captures first; 3 in 40,000 of the random ones.
EQUALS = ["fen n7/1p2nb1p/1NrrB2k/3p2N1/p7/2PP1BK1/2R5/8 w - - 0 1",
          "fen 7Q/2R5/2q1b1P1/2N2p2/2r5/P1P5/kpQK1B1p/2rb4 b - - 0 1",
          "fen 8/r3p3/1k4bp/R2BpBP1/K2PP1q1/3n2n1/2P2bN1/3N4 b - - 1 1",
          # On d8 one white pawn recaptures and promotes, and later so does the other.
          "fen 1rQQ2rR/1pPKPn2/1PNP4/2P5/2R3N1/2b4B/8/2k5 b - - 0 1"]


# As much and as little as the evaluation can meet.
EDGES = ["fen 4k3/8/8/8/8/8/8/4K3 w - - 0 1", "fen Kbnn1kb1/PP1q4/q4q2/2q4q/4q3/1q4q1/3q4/r6r b - - 0 1",
         "fen 4k3/8/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1", "fen 4knnn/nnnnnnn1/8/8/8/8/1NNNNNNN/NNN1K3 w - - 0 1",
         "fen 2b1kb2/bbbbbbbb/8/8/8/8/BBBBBBBB/2B1KB2 w - - 0 1", "fen r3k2r/rrrrrrrr/8/8/8/8/RRRRRRRR/R3K2R b - - 0 1",
         "fen 4k3/8/P7/P6p/P6p/P6p/P6p/4K3 w - - 0 1", "fen n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1"]


def crowded(count, seed):
    """Random positions that the model takes, with many exchanges: most pieces stand about one
    square, which is on the first or last rank one time in three or more."""
    random = Random(seed)
    lines = []
    while len(lines) < count:
        board = chess.Board(None)
        centre = random.randrange(64)
        if random.random() < 1 / 3:
            centre = centre % 8 + random.choice((0, 56))
        for colour in chess.COLORS:
            pieces = [chess.KING] + random.sample([1] * 8 + [2, 2, 3, 3, 4, 4, 5],
                                                  random.randrange(4, 16))
            for piece in pieces:
                square = random.choice(NEAR[centre] if random.random() < 0.8 else chess.SQUARES)
                if board.piece_at(square) and piece != chess.KING or \
                        piece == chess.PAWN and chess.square_rank(square) in (0, 7):
                    continue
                board.set_piece_at(square, chess.Piece(piece, colour))
        board.turn = random.random() < 0.5
        if len(board.pieces(6, True)) == len(board.pieces(6, False)) == 1 and not board.was_into_check():
            lines.append(f"fen {board.fen()}")
    return lines


# What stands beside a king that meets a bare one: first all that cannot mate, then what can. Bishops
# are L and D for the colour of their square.
AGAINST_BARE = ["", "N", "L", "D", "NN", "LL", "DDD",
                "NNN", "NNNN", "LN", "DDN", "LNN", "LD", "LLD", "P", "R", "Q", "NP", "NNR", "LLQP",
                "QQQQQQQ", "QQQQQQQQQ"]             # near the limit of a score and at it, with Classic


def bare_kings(count, seed):
    """Random positions with a bare king: each set of pieces in turn, for both sides, either to move."""
    random = Random(seed)
    lines = []
    while len(lines) < count:
        n = len(lines)
        strong, turn = bool(n & 1), bool(n & 2)
        board = chess.Board(None)
        squares = random.sample(chess.SQUARES, 64)
        for kind in "k" + "K" + AGAINST_BARE[n // 4 % len(AGAINST_BARE)]:
            fits = {"L": lambda s: chess.BB_LIGHT_SQUARES >> s & 1, "D": lambda s: chess.BB_DARK_SQUARES >> s & 1,
                    "P": lambda s: 0 < chess.square_rank(s) < 7}.get(kind, lambda s: True)
            square = next(s for s in squares if fits(s))
            squares.remove(square)
            piece = chess.PIECE_SYMBOLS.index(kind.lower() if kind not in "LD" else "b")
            board.set_piece_at(square, chess.Piece(piece, strong ^ (kind == "k")))
        board.turn = turn
        if not board.was_into_check() and chess.square_distance(board.king(True), board.king(False)) > 1:
            lines.append(f"fen {board.fen()}")
    return lines


def make(*arguments):
    return subprocess.run(["make", "-s", "-C", str(ROOT), f"EVAL={EVAL}", *map(str, arguments)],
                          capture_output=True, text=True)


def shadow(image, *arguments, program="shadow"):
    return subprocess.run([BUILD / program, image, *map(str, arguments)],
                          capture_output=True, text=True)


@pytest.fixture(scope="module")
def image():
    made = make("image", f"{MADE}/shadow")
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
    lines = POSITIONS[::5] + RARE_LINES + EDGES

    def run(half):
        (tmp_path / str(half)).write_text("\n".join(lines[half::2]) + "\n")
        return shadow(image, tmp_path / str(half), 200)

    with ThreadPoolExecutor() as pool:
        for half, result in enumerate(pool.map(run, range(2))):
            assert result.returncode == 0, result.stderr
            assert f"\n{len(lines[half::2])} positions" in result.stdout
            for name in ROUTINES:
                calls = re.search(rf"^{name} +([\d.]+)", result.stdout, re.M)
                assert calls and float(calls[1]) > 0, name


def assembly_perft(image, positions):
    """The 6502 code generates, tests, plays and takes back every move, on its own memory. No move comes from the model."""
    def count(position):
        fen, depth = position
        result = shadow(image, "perft", depth, fen)
        assert result.returncode == 0, result.stderr
        return int(result.stdout.split()[0])
    with ThreadPoolExecutor(4) as pool:
        return list(pool.map(count, positions))


def test_perft_of_the_assembly(image):
    """As deep as the model in test_perft.py: 15 million positions, counted by python-chess before."""
    expected = json.loads((ROOT / "tests/perft_expected.json").read_text())
    assert assembly_perft(image, PERFT) == [expected[fen][depth - 1] for fen, depth in PERFT]


@pytest.mark.parametrize("offset,change,count", [(0x78 - 0x10, 0xE0, 9429), (0x78 + 0x0E, 0x01, 9729)])
def test_perft_of_the_assembly_finds_a_wrong_table(image, tmp_path, offset, change, count):
    """One byte is wrong of JOINED, which says what attacks along which line: one square down, and a knight's jump."""
    fen = PERFT[5][0]
    wrong = altered(image, tmp_path, symbols(image)["JOINED"] + offset, change)
    assert assembly_perft(image, [(fen, 3)]) == [9483] and assembly_perft(wrong, [(fen, 3)]) == [count]


def test_random_games_and_crowded_positions(image, tmp_path):
    """Games by commit, with a walk up and down the plies of a search from one position of each.
    In 2,000 crowded positions, at the root alone, the exchange of every
    capture, 8 random values each for move_pseudo_legal, twice over, and the order of all moves
    with a history full of equals. Side by side, for time."""
    with ThreadPoolExecutor() as pool:
        played = pool.submit(shadow, image, "games", 200)
        lines = [MOST_MOVES] + EQUALS + crowded(1995, 6)
        tried = []
        for i in range(4):
            (tmp_path / str(i)).write_text("\n".join(lines[i::4]) + "\n")
            tried.append(pool.submit(shadow, image, tmp_path / str(i), 1))
    result = played.result()
    assert result.returncode == 0, result.stderr
    games, moves, reversible, *rare = map(int, re.findall(r"\d+", result.stdout.split("\n")[0]))
    assert games == 200 and moves > 40000 and reversible > 100
    assert len(rare) == 9 and all(rare), result.stdout       # castling, en passant, promotions
    for run in tried:
        assert run.result().returncode == 0, run.result().stderr
        assert "\n500 positions, " in run.result().stdout


@pytest.fixture(scope="module")
def other_tables(image, tmp_path_factory):
    """By TT_KB: an image and the shadow for it. The one with 2 KB is placed elsewhere too."""
    elsewhere = ("BASE=0x4000", "WORK=0xC000", "TT=0x1000", "ZP=0x90", "STORAGE_MOVES=330")

    def build(size, *variables):
        where = tmp_path_factory.mktemp(f"tt{size}")
        for name in ("gen_tables", "tables.s", "constants.inc"):
            shutil.copy2(image.parent / name, where)
        made = make("image", f"{MADE}/shadow-tt{size}", f"IMAGE={where}", f"TT_KB={size}", *variables)
        assert made.returncode == 0, made.stdout + made.stderr
        return f"shadow-tt{size}", where / "core"
    with ThreadPoolExecutor() as pool:
        none, small = pool.submit(build, 0), pool.submit(build, 2, *elsewhere)
        built = {0: none, 2: small}
        if CLASSIC:                             # with the network there is no room for its code
            built[12] = pool.submit(build, 12, "ROMS=0", "TT=0xC000")
        return {4: ("shadow", image)} | {size: made.result() for size, made in built.items()}


@pytest.mark.parametrize("size", [0, 2, 4, *[12] * CLASSIC])
def test_the_table_is_the_models_after_every_store(other_tables, size):
    """Random stores to few places, mates of both signs among them, and every look between."""
    program, image = other_tables[size]
    result = shadow(image, "table", 5000, program=program)
    assert result.returncode == 0, result.stderr
    same = int(re.match(r"5000 stores agree, (\d+) replace the same position", result.stdout)[1])
    assert same > 300 if size else same == 0


def test_a_shadow_for_another_table_is_refused(other_tables):
    result = shadow(other_tables[0][1], "table", 1)
    assert result.returncode == 1 and "a table of 0 KB, this program one of 4" in result.stderr


def test_bare_kings(image, tmp_path):
    """The root and some moves, so that evaluate sees 500 positions and those after them."""
    lines = bare_kings(500, 8)
    (tmp_path / "positions").write_text("\n".join(lines) + "\n")
    result = shadow(image, tmp_path / "positions", 3)
    assert result.returncode == 0, result.stderr
    assert "\n500 positions, " in result.stdout
    assert re.search(r"^evaluate  ", result.stdout, re.M)


def test_room_and_the_fifty_moves(image):
    """has_room from every start, 0 to 448, or 431 with Classic. The first position has nine queens, two each of the others
    and a king, the second 8 pawns that can promote."""
    positions = [MOST_MOVES[4:], "8/PPPPPPPP/8/8/8/k7/8/7K w - - 0 1", "7k/8/K7/8/8/8/pppppppp/8 b - - 0 1",
                 "k7/pppppppp/8/8/8/8/PPPPPPPP/K7 w - - 0 1"]
    result = shadow(image, "limits", *positions)
    assert result.returncode == 0, result.stderr
    room = 431 if CLASSIC else 448
    assert re.findall(rf"room from (\d+) starts of {room + 1}", result.stdout) == [
        str(room + 1 - most) for most in (321, 8 + 8 * 12, 8 + 8 * 12, 8 + 8 * 4)]


@of_the_network
def test_a_wrong_weight_is_noticed(image, tmp_path):
    """That of a white pawn on e4."""
    program = image.with_suffix(".bin").read_bytes()
    names = symbols(image)
    low, page = (program[names[n] - names["image_start"] + 0x34] for n in ("ROW_LOW", "ROW_PAGE"))
    (tmp_path / "positions").write_text("startpos\n")
    wrong = altered(image, tmp_path, names["WEIGHT_ROWS"] + 256 * page + low, 0x01)
    result = shadow(wrong, tmp_path / "positions", 200)
    assert result.returncode == 1
    assert re.search(r"make is wrong in .*: \w\we4: unit\+0 ", result.stderr), result.stderr


@pytest.mark.parametrize("table,offset,change,routine", [
    ("JOINED", 0x78 + 0x0E, 0x01, "in_check_after"),    # one of a knight's jumps
    ("JOINED", 0x78 - 0x10, 0xE0, "move_legal"),        # one square down
    ("SEEN_ORTHO", 12, 0xE0, "attack_scan"),            # a black rook attacks no more
    ("VALUE", 10, 0x07, "exchange_ok"),                 # a black knight is worth 4
])
def test_a_wrong_table_is_noticed(image, tmp_path, table, offset, change, routine):
    (tmp_path / "positions").write_text("\n".join(POSITIONS[:20]) + "\n")
    wrong = altered(image, tmp_path, symbols(image)[table] + offset, change)
    if table == "JOINED":           # move_pseudo_legal reads it too, and would be the first to say so
        names = wrong.with_suffix(".sym")
        names.write_text(names.read_text().replace(" move_pseudo_legal\n", " absent\n"))
    result = shadow(wrong, tmp_path / "positions", 200)
    assert result.returncode == 1
    assert re.search(rf"{routine} is wrong in [\w/]+ [wb] .*: ", result.stderr), result.stderr


def test_a_missing_toolchain_is_an_error(tmp_path):
    made = make("image", "MOS=/nowhere", f"IMAGE={tmp_path}")
    assert made.returncode != 0
    assert "needs the llvm-mos toolchain, not found in /nowhere" in made.stderr


def test_a_missing_routine_is_reported(image, tmp_path):
    (tmp_path / "positions").write_text(POSITIONS[0] + "\n")
    copy = altered(image, tmp_path, symbols(image)["image_start"], 0)
    text = copy.with_suffix(".sym").read_text()
    for names, status in ((ROUTINES[2:3], 0), (ROUTINES + OUTSIDE_SEARCH, 1)):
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
    ("king_safe", "sta node_arrays+9", "move_legal", "in node_alpha_low+9"),
    ("king_safe", f"sta {EVALUATION_STATE}+3", "move_legal", f"in {EVALUATION_STATE}+3"),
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
    ("slider", "rts", "move_legal", "called legal"),                       # nothing is pinned
]


def with_faults(image, where, positions, nodes, file, changes, *arguments, program="shadow", variables=()):
    """What shadow says of the core with each of these changes, old and new text once or more, to a file. It searches
    the positions, or without them plays as many games as nodes says, or does what arguments say."""
    (where / "positions").write_text("\n".join(positions or ()) + "\n")

    def run(i):
        source, built = where / f"source{i}", where / f"built{i}"
        shutil.copytree(ROOT / "src", source)
        built.mkdir()
        for name in ("gen_tables", "tables.s", "constants.inc"):
            shutil.copy2(image.parent / name, built)
        text = (source / file).read_text()
        for old, new in zip(changes[i][::2], changes[i][1::2]):
            assert text.count(old) == 1, old
            text = text.replace(old, new)
        (source / file).write_text(text)
        link = (source / "link.ld").read_text()     # a fault may move what must not cross a page, and need one more
        assert "CODE_LIMIT = 14336;" in link
        link = link.replace("CODE_LIMIT = 14336;", "CODE_LIMIT = 15360;")
        (source / "link.ld").write_text(re.sub(r'ASSERT\(.*"\w+ crosses a page: slower, move it"\)', "", link))
        made = make("image", f"ASM={source}", f"IMAGE={built}", "WORK=0x8400", "TT=0xC000", *variables)
        assert made.returncode == 0, made.stdout + made.stderr
        return shadow(built / "core", *(arguments or (where / "positions" if positions else "games", nodes)), program=program)
    with ThreadPoolExecutor(8) as pool:
        return list(pool.map(run, range(len(changes))))


def test_a_routine_that_breaks_its_contract_is_noticed(image, tmp_path):
    results = with_faults(image, tmp_path, POSITIONS[:3], 200, "attack.s",
                          [(f"\n{label}:", f"\n{label}:\n{code}\n") for label, code, *_ in FAULTS])
    for (label, code, routine, what), result in zip(FAULTS, results):
        assert result.returncode == 1, code
        assert f"{routine} is wrong in " in result.stderr and what in result.stderr, \
            (code, result.stderr)
        if label == "king_safe":            # the move at fault is named, not the last one
            fen, move = re.search(r" in (.*?): (\w+): ", result.stderr).groups()
            board = chess.Board(fen)
            assert board.piece_type_at(chess.parse_square(move[:2])) == chess.KING, result.stderr


# Old and new text in moves.s, the generator it spoils, and what is said of it.
GENERATOR_FAULTS = [
    ("clc, 0x01, -0x01,", "clc, -0x01, 0x01,", "gen_captures", "move "),            # order
    (", , 0x21, 0x1F,", ", , 0x1F, 0x21,", "gen_captures", "move "),
    ("d, 0x0E, 0x12,", "d, 0x12, 0x0E,", "gen_quiets", "move "),
    ("        ora #0x80\n        jsr put_known\n", "", "gen_captures", "move "),   # no bishop
    ("        bpl with_ep\n", "", "gen_captures", "move "),
    ("        lda #LAST_W\n", "        lda #0x50\n", "gen_captures", "in last_rank_w+1"),
    ("        inc put_to+2\n", "", "gen_captures", "move "),
    ("        ora board-3,x\n", "", "gen_quiets", "move "),
    ("        cpx #\\home\n", "        cpx #0x40\n", "gen_quiets", " moves, not "),
    ("\ndone_\\c:\n", "\ndone_\\c:\n        ldx end\n        sta storage_to,x\n", "gen_captures",
     "outside its moves"),
    ("\nquiets_done:\n", "\nquiets_done:\n        sta (end),y\n", "gen_quiets", "outside its moves"),
    ("\nquiets_done:\n", "\nquiets_done:\n        dey\n", "gen_quiets", " moves, not "),
    ("\ngen_quiets:\n", "\ngen_quiets:\n        stx nodes\n", "gen_quiets", "in nodes+0"),
]


def test_a_wrong_generator_is_noticed(image, tmp_path):
    results = with_faults(image, tmp_path, RARE_LINES, 50, "moves.s",
                          [change[:2] for change in GENERATOR_FAULTS])
    for (*change, routine, what), result in zip(GENERATOR_FAULTS, results):
        assert result.returncode == 1, change
        assert f"{routine} is wrong in " in result.stderr and what in result.stderr, \
            (change, result.stderr)


# The same for make, unmake and evaluation: the file, old and new text, and what is said.
STATE_FAULTS = [
    ("position.s", "        sta halfmoves+1,x\n        clv\n", "        clv\n", "halfmoves+"),
    ("position.s", "        eor #HASH_BLACK_\\k\n        eor now_hash+PAST*\\k,x\n        eor (",
     "        eor now_hash+PAST*\\k,x\n        eor (", "now_hash+"),
    ("position.s", "        eor #HASH_BLACK_\\k\n        eor now_hash+PAST*\\k,x\n        sta",
     "        eor now_hash+PAST*\\k,x\n        sta", "now_hash+"),
    ("position.s", "        .byte 2,0,0,0,3,", "        .byte 2,0,0,0,1,", "castle+0"),
    ("position.s", "1:      dec others+1\n", "1:\n", "others+1"),
    ("position.s", "        jsr key_out_ep\n        sec\n", "        jsr key_out_ep\n        clc\n",
     "the carry does not tell en passant"),
    ("position.s", "        jmp en_passant\n", "        sec\n        rts\n", "ep+0"),
    ("position.s", "        lda kept\n        jsr key_piece\n", "", "now_hash+"),
    ("position.s", "        lda undo_ep,x\n        sta ep\n        .if CLASSIC == 0\n        lda log_top\n        bmi",
     "        .if CLASSIC == 0\n        lda log_top\n        bmi", "unmake is wrong"),
    ("position.s", "        bpl make_ep\n", "        bpl make_ep\n        stx nodes\n",
     "in nodes+0"),
    # Accumulators or sums that wait, and what make says of the table.
    ("position.s", "        lda #0x80\n        sta seen\n1:\n", "1:\n", "does not have the position"),     # en passant
    ("position.s", "        bpl update_now                  ; promotion, castling, en passant\n", "",
     "unmake is wrong|make is wrong|update_late is wrong"),
    ("position.s", "        look_alike quiet_waits\n", "        cmp table_first,y\n        beq quiet_waits\n", "does not have the position"),
    ("position.s", "        beq 2f\n        cmp table_second,y\n        bne 3f\n",
     "        beq 2f\n        bne 3f\n", "does not have the position"),
]
STATE_FAULTS += [
    # The state of Classic, move by move, and its evaluation.
    ("position.s", "        sty pointer\n        pawn_keys\n", "        sty pointer\n", "make is wrong .*pawn_key+"),
    ("position.s", "        ldx pointer\n        pawn_bits\n        ldy pointer\n", "        ldy pointer\n",
     "make is wrong .*pawns+"),
    ("position.s", "        jsr toggle_pawn\n        txa\n", "        txa\n", "make is wrong .*pawns+"),        # taken
    ("position.s", "        sbc OFFICER,x\n        sta officers\n2:\n", "2:\n", "make is wrong .*officers+0"),
    ("position.s", "        jsr castled_rook\n", "", "[eg]1g1: sum|[eg]8g8: sum"),
    ("position.s", "        jsr pawn_moves\n        txa\n        tay\n", "", "[a-h][45][a-h][36]: pawns+"),
    ("position.s", "        jsr taken_ep\n", "", "[a-h][45][a-h][36]: sum"),
    ("position.s", "        adc OFFICER,x\n        sta officers\n        .else\n        lda kept\n        ldx #to_row\n",
     "        .else\n        lda kept\n        ldx #to_row\n", "[a-h][18][qrbn]: officers+0"),
    ("position.s", "        pawn_keys                       ; the one", "        ; the one", "[a-h][18][qrbn]: pawn_key+"),
    ("position.s", "        jmp promoted_pawn\n", "        clc\n        rts\n", "[a-h][18][qrbn]: sum"),
    ("position.s", "        lda mv_to                       ; without", "        lda mv_code                     ; without",
     "make is wrong .*[a-h][18][qrbn]: "),
    ("position.s", "        sta board,y\n        .if CLASSIC\n        and #7\n        cmp #PAWN\n        beq pawn_back\n",
     "        sta board,y\n        .if CLASSIC\n", "unmake is wrong .*pawns+"),
    ("position.s", "        jmp set_turn\n", "        rts\n", "unmake is wrong .*turn"),
    ("position.s", "        tax\n        jmp toggle_pawn\n", "        rts\n", "unmake is wrong .*pawns+"),
    ("position.s", "2:      and #7\n        cmp #PAWN\n        beq 3f\n", "2:      and #7\n        cmp #PAWN\n        bne 3f\n",
     "unmake is wrong"),
    ("position.s", "        jsr pawn_back\n        jmp 4f\n", "        jmp 4f\n", "unmake is wrong .*pawns+"),
    ("eval_classic.s", "        quiet 6, 1\n", "        quiet 6, 0\n",
     "make is wrong .*sum of the endgame|update_late is wrong .*sum of the endgame"),
    ("eval_classic.s", "        and #4\n        bne other_wing\n", "", "make is wrong .*turn|update_late is wrong .*turn"),
    ("eval_classic.s", "        lda undo_to-1,x\n        eor turn,y\n", "        lda undo_to-1,x\n        eor turn\n",
     " is wrong .*sum of the"),
    ("eval_classic.s", "        adc TAKEN_REST,y\n", "", "make is wrong .*rest+|update_late is wrong .*rest+"),
    ("eval_classic.s", "        lda rest,x\n        sta rest+1,x\n        .irp", "        .irp", "make_null is wrong .*rest+"),
    ("eval_classic.s", "        adc BELOW,y\n", "        adc #60\n", "evaluate_near is wrong .*score"),
    ("eval_classic.s", "        bne 3f\n        tya\n        ror a\n", "        tya\n        ror a\n", "is wrong .*rest+"),
    ("eval_classic.s", "        sta_next \\i\n        .endr\n        next_ply\n\n; ----", "        .endr\n        next_ply\n\n; ----",
     "make_null is wrong .*sum of the"),
    ("eval_classic.s", "1:      ora turn_left\n        ora #0x70\n", "1:      ora #0x70\n", "turn_black+0"),
    ("eval_classic.s", "        iny\n        sty change_from\n", "        sty change_from\n", "make is wrong .*sum of the"),
    ("eval_classic.s", "        lda FILE_BIT,x\n        ora \\runners\n", "        lda FILE_BIT,x\n",
     "evaluate_terms is wrong"),
    ("eval_classic.s", "        ora cache_black,x\n", "", "evaluate_terms is wrong .*score"),
    ("eval_classic.s", "1:      jmp miss\n", "1:\n", "evaluate_terms is wrong"),
    ("eval_classic.s", "        inc bishops\n", "", "evaluate_terms is wrong .*score"),
    ("eval_classic.s", "        bcs middlegame\n", "", "evaluate_terms is wrong .*score"),
    ("eval_classic.s", "        cmp #>MOST\n        bcs limit_above\n", "", "evaluate_terms is wrong .*score"),
    ("eval_classic.s", "2:      cmp #>(LEAST+0x100)\n        bcc limit_below\n", "2:\n", "evaluate_terms is wrong .*score"),
    ("eval_classic.s", "        lda distance+1\n        beq small\n", "        lda #0\n        beq small\n",
     "evaluate_terms is wrong .*score"),
] if CLASSIC else [
    # How the sides see the files. The view stays that of the root when a king crosses the middle.
    ("position.s", "        lda #KING_QUIET\n", "        lda mv_to\n        and #4\n        eor #4\n        beq 9f\n"
     "        lda #0x70\n9:      sta other_half\n        lda #KING_QUIET\n", "make is wrong"),
    ("position.s", "        ora #0x20\n", "", "1[gc]1: unit+|8[gc]8: unit+"),       # castling
    ("position.s", "        eor other_half\n        sta to_row_2-to_row,x\n", "        sta to_row_2-to_row,x\n",
     "[a-h][18][qrbn]: unit+"),             # promotions
    ("position.s", "        eor #0x10+BLACK\n", "        eor #0x10+BLACK\n        ldx to_row\n        stx to_row_2\n",
     "[ce]5d6: unit+|[ce]4d3: unit+"),      # en passant
    ("position.s", "        eor other_half\n        sta cap_row\n", "        sta cap_row\n", "unit+"),       # the piece taken
    ("position.s", "        dec ply                         ; as", "        ; as", "update_late is wrong"),
    ("position.s", "        sta seen\n        .if CLASSIC == 0\n        lda log_top\n        sta log_base,x\n",
     "        sta seen\n        .if CLASSIC == 0\n", "unmake is wrong"),
    ("eval.s", "        lda pointer\n        eor other_half\n        sta pointer\n7:",
     "7:", "eval_reset is wrong"),
    ("eval.s", "        lda list_sq+BLACK_LIST\n        view_of_king\n", "        lda list_sq\n        view_of_king\n",
     "eval_reset is wrong"),
]
GAME_FAULTS = [                             # noticed in random games
    ("position.s", "        inc fullmove\n", "", "fullmove+0"),
    ("position.s", "        adc #GAME_PLIES-4\n", "        adc #GAME_PLIES-6\n", "not seen"),
    ("position.s", "\nunmake:\n", "\nunmake:\n9:      dex\n        bne 9b\n8:      dex\n        bne 8b\n",
     "over its limit of cycles"),
]
GAME_FAULTS += [
    # Few searches have what these need: a window 257 wide, and a score far off with 2 or 3 plies left.
    ("eval_classic.s", "        sbc SPAN_HIGH,y\n", "        sbc #0\n", "evaluate_near is wrong .*score"),
    ("eval_classic.s", "        bne in_full\n        ldy ply\n", "        ldy ply\n", "evaluate_near is wrong .*score"),
] if CLASSIC else [
    ("eval.s", "2:      patch_unit\n        txa\n", "2:      txa\n", "evaluate_white+"),
    ("eval.s", "2:      patch_unit\n        ldx ply\n", "2:      ldx ply\n", "evaluate_white+"),
    ("eval.s", "#0x0F\n        tax\n        dec acc_high,x\n",
     "#0x0F\n        tax\n        inc acc_high,x\n", "unit+"),
    ("position.s", "        jsr event\n        ldx kept\n", "        ldx kept\n", "unit+"),
    # In deep positions.
    ("position.s", "        bmi update_now                  ; nothing", "        ; nothing", " is wrong"),
    ("eval.s", "        sta log_base,x                  ; it is the first, so X < DEEP_PLY\n", "",
     "unmake is wrong"),
    ("eval.s", "        stx deep_from\n", "", "deep_from+0"),
    ("eval.s", "        cpx deep_from\n        bne still_deep\n", "",
     "unmake is wrong|evaluate_net is wrong"),        # whichever comes first
    ("eval.s", "        ldx #LAST\n        jsr rebuild\n", "        ldx #LAST-1\n        jsr rebuild\n",
     "evaluate_net is wrong"),
    ("eval.s", "        jsr patch_all\n        lda score\n", "        lda score\n",
     "evaluate_net is wrong"),
    ("eval.s", "4:      pla\n        sta acc_high,x\n", "4:      pla\n", "evaluate_net is wrong"),
    ("eval.s", "        sec\n        terms black, 1\n", "        clc\n        terms black, 1\n",
     "score "),
]


def test_a_wrong_make_or_evaluation_is_noticed(image, tmp_path):
    evaluation, lines = ("eval_classic.s", RARE_LINES + EDGES) if CLASSIC else ("eval.s", RARE_LINES)
    for i, (file, all_faults, positions, number) in enumerate((
            ("position.s", STATE_FAULTS, lines, 50), (evaluation, STATE_FAULTS, lines, 50),
            ("position.s", GAME_FAULTS, None, 20), (evaluation, GAME_FAULTS, None, 20))):
        faults = [fault for fault in all_faults if fault[0] == file]
        (tmp_path / str(i)).mkdir()
        results = with_faults(image, tmp_path / str(i), positions, number, file,
                              [fault[1:3] for fault in faults])
        for (*fault, what), result in zip(faults, results):
            assert result.returncode == 1, fault
            assert " is wrong in " in result.stderr and any(
                re.search(text.replace("+", r"\+"), result.stderr) for text in what.split("|")), \
                (fault, result.stderr)


@of_the_network
def test_a_full_log(image, tmp_path):
    """No search of the tests fills the log. One that is full after 4 events does, and nothing goes wrong; nor
    with one that is full from the start, unless the update goes on and log_top comes to DEEP."""
    line = "        .set LAST, PLIES-1 "
    short, full = ((line, f"        .set LOG_START, {start}\n" + line) for start in (0x7C, 0xF8))
    guard = "        bpl 2f\n1:      jmp update_deep\n"
    *right, wrong = with_faults(image, tmp_path, RARE_LINES, 200, "eval.s",
                                [short, full, (*full, guard, guard.replace("bpl", "bne"))])
    assert [result.returncode for result in right] == [0, 0], right
    assert wrong.returncode == 1 and "is wrong in" in wrong.stderr, wrong.stderr


# The same for what puts moves in order, in crowded positions.
ORDER_FAULTS = [
    ("        cpx ep\n        beq exchange_yes\n", "", "exchange_ok", "called losing"),
    ("        beq exchange_long               ; else", "        ; else", "exchange_ok",
     "called losing"),                      # no pawn promotes, at the first recapture
    ("6:      jsr is_home\n        bne exchange_good\n", "6:      jmp exchange_good\n", "exchange_ok",
     "g8d8: not called losing"),            # nor at a later one
    ("        beq 1f                          ; equals", "        ; equals", "exchange_ok", "called"),
    ("        eor #KING+BLACK\n", "        eor #QUEEN+BLACK\n", "exchange_ok", "it left 05"),
    ("        lda #NONE\n        pha\n        lda mv_from\n        pha\n",
     "        lda #NONE\n        pha\n", "exchange_ok", "it left 00"),
    ("        bcc capture_next\n        beq capture_tie\n", "        bcc capture_next\n",
     "take_best_capture", "mv_from+0"),
    ("        adc #QUEEN\n", "        adc #PAWN\n", "take_best_capture", ""),
    ("        ldy others+1\n", "", "wins_too_little", ""),
    ("        beq quiet_end                   ;", "        jmp quiet_next                  ;",
     "find_best_quiet", ""),                # nothing is better than 255
    ("        jsr halve_history\n", "", "add_history", "history+"),
    ("        ora board-3,x\n", "", "move_pseudo_legal", "called possible"),
    ("        cpy ep\n        beq 1f\n        cpy #0x68", "        cpy #0x68", "is_quiet", "called quiet"),
]


def test_a_wrong_order_is_noticed(image, tmp_path):
    results = with_faults(image, tmp_path, EQUALS + crowded(50, 7) + RARE_LINES, 1, "exchange.s",
                          [fault[:2] for fault in ORDER_FAULTS])
    for (*fault, routine, what), result in zip(ORDER_FAULTS, results):
        assert result.returncode == 1, fault
        assert f"{routine} is wrong in " in result.stderr and what in result.stderr, \
            (fault, result.stderr)


# The same for the table, in random stores.
TABLE_FAULTS = [
    ("        bcc find_other                  ;", "        rts                             ;", "table_find",
     "not found"),                          # one byte alike in the first place
    ("        lda now_hash+PAST,x\n        cmp (table_ptr),y\n        bne 2f\n", "", "table_find",
     "found, but"),                         # hash bits 9 to 15 are not compared
    ("        beq 2f                          ; empty", "        ; empty", "table_find", "found, but"),
    ("        bcc 2f\n        bne store_first\n", "        bcc 2f\n        bcs store_first\n", "table_store", "of entry+"),   # equals
    ("        eor other_search\n        ora #0xC0\n", "        eor other_search\n", "table_store", "of entry+"),
    ("        cmp least\n        bcc 9f\n", "", "table_store", "of entry+"),
    ("        bcc 1f\n        lda #MOST_DEPTH\n", "        bcc 1f\n", "table_store", "of entry+"),
    ("        eor other_search                ;", "        ;", "table_store", "of entry+"),
    ("        lda found_score+1\n        eor #0x80\n", "        lda found_score+1\n", "table_read",
     "found_score"),                        # a mate moved the wrong way
]
# And for what is asked of the lists, against bare kings or from every start.
BARE_FAULTS = [
    ("        adc #1                          ; and the carry", "        ; and the carry", "evaluate", "score "),
    ("        cmp #0x30                       ;", "        cmp #0x31                       ;", "evaluate",
     "score "),
    ("        beq 3f\n", "        bne 3f\n", "evaluate", "score "),
    ("        cmp #PAWN                       ;", "        cmp #KNIGHT                     ;", "has_piece", ""),
]
BARE_FAULTS += [                                                            # more than the limit leaves room for
    ("        sbc #>(MOST_BARE+1)\n        bcc 3f\n", "        sbc #>(MOST_BARE+1)\n        jmp 3f\n", "evaluate", "score "),
    ("        sbc #>LEAST_BARE\n        bcs 3f\n", "        sbc #>LEAST_BARE\n        jmp 3f\n", "evaluate", "score "),
] if CLASSIC else []
LIMIT_FAULTS = [
    ("        lda #12\n", "        lda #13\n", "has_room", "no, not yes"),
    ("6:      cmp #0x60 ", "6:      cmp #0x70 ", "has_room",
     "yes, not no"),
    ("        inc needed+1\n", "", "has_room", "yes, not no"),
    ("        adc #99-32\n", "        adc #98-32\n", "fifty_out_of_reach", "no, not yes"),
]


def test_a_wrong_table_or_limit_is_noticed(image, tmp_path):
    groups = [("table.s", TABLE_FAULTS, "table", 5000), ("bareking.s", BARE_FAULTS),
              ("bareking.s", LIMIT_FAULTS, "limits", "7k/pppppppp/8/8/8/8/PPPPPPPP/K7 b - - 0 1", MOST_MOVES[4:],
               "8/PPPPPPPP/8/8/8/k7/8/7K w - - 0 1")]

    def run(i):
        file, faults, *arguments = groups[i]
        (tmp_path / str(i)).mkdir()
        return with_faults(image, tmp_path / str(i), bare_kings(4 * len(AGAINST_BARE), 9), 1, file,
                           [fault[:2] for fault in faults], *arguments)
    with ThreadPoolExecutor() as pool:
        for (_, faults, *_), results in zip(groups, pool.map(run, range(len(groups)))):
            for (*fault, routine, what), result in zip(faults, results):
                assert result.returncode == 1, fault
                assert f"{routine} is wrong in " in result.stderr and what in result.stderr, \
                    (fault, result.stderr)


# With 12 KB, in the file of its own.
LARGE_FAULTS = [
    ("        beq find_back_1                 ; empty\n", "", "found, but"),
    ("        beq 1f\n        inc table_ptr+1\n", "", "of entry+"),                  # its own place is always the first
    ("        bcs 3f\n", "        beq 1f\n        bcs 3f\n1:\n", "of entry+"),       # of equals the last
    ("        sei\n", "", "interrupts are on"),
    ("        lda #0x34\n", "        lda #0x36\n", "the I/O or the KERNAL is there"),
    ("        adc #0x10\n", "", "it left "),                                         # into the hole
]


@pytest.mark.skipif(not CLASSIC, reason="with the network there is no room for it")
def test_a_wrong_large_table_is_noticed(image, other_tables, tmp_path):
    results = with_faults(image, tmp_path, None, 0, "table_12k.inc", [fault[:2] for fault in LARGE_FAULTS], "table", 5000,
                          program="shadow-tt12", variables=("TT_KB=12", "ROMS=0"))
    for (*fault, what), result in zip(LARGE_FAULTS, results):
        assert result.returncode == 1 and what in result.stderr, (fault, result.stderr)


def builds(where, image, cases):
    """What make says to each of these, side by side. The tables are the same for all."""
    def build(i):
        directory = where / str(i)
        directory.mkdir()
        for name in ("gen_tables", "tables.s", "constants.inc"):
            shutil.copy2(image.parent / name, directory)
        made = make("image", f"IMAGE={directory}", *cases[i])
        assert made.returncode != 0 and not (directory / "core.bin").exists(), cases[i]
        return made.stdout + made.stderr
    with ThreadPoolExecutor(8) as pool:
        return list(pool.map(build, range(len(cases))))


def test_a_wrong_configuration_does_not_link(image, tmp_path):
    cases = [
        ("BASE=0x5000", "evaluation data or game.s touches $A000-$BFFF or $D000-$FFFF"),
        ("BASE=0x7000", "code touches $A000-$BFFF or $D000-$FFFF"),
        ("WORK=0x9800", "working memory touches $A000-$BFFF or $D000-$FFFF"),
        ("WORK=0xD000", "working memory touches $A000-$BFFF or $D000-$FFFF"),
        ("TT=0xC800", "transposition table touches $A000-$BFFF or $D000-$FFFF"),
        ("TT_KB=3", "TT_KB must be 0, 2, 4 or 12"),
        ("TT_KB=12 ROMS=0", "a table of 12 KB needs TT=0xC000, ROMS=0 and EVAL=classic"),
        ("TT_KB=12 TT=0xC000", "a table of 12 KB needs TT=0xC000, ROMS=0 and EVAL=classic"),
        ("WORK=0x8080", "BASE, WORK and TT must begin a page"),
        ("ZP=0xC1", "zero page ends after $FF"),
        ("ZP=0xB0", "zero page ends after $FF" if CLASSIC else "would read from $D000 on"),
        ("ZP=0x00", "zero page must begin at $02 or later"),
        ("STORAGE_MOVES=700", "working memory exceeds 4096 bytes"),
        ("STORAGE_MOVES=320", "STORAGE_MOVES must be over 320"),
        ("BOOK=2", "BOOK must be 0 or 1"),
        ("ROMS=2", "ROMS must be 0 or 1"),
        ("BOOK=1 BASE=0x4000", "book touches $A000-$BFFF or $D000-$FFFF"),
        ("TT=0xD000", "transposition table touches $A000-$BFFF or $D000-$FFFF"),
        # Left out, WORK follows the image and TT follows WORK: there has to be room.
        ("BASE=0x4000", "working memory touches $A000-$BFFF or $D000-$FFFF"),
        ("WORK=0xC000", "transposition table touches $A000-$BFFF or $D000-$FFFF"),
        ("BASE=0x0100", "the image touches the zero page or the stack"),
        ("WORK=0x0000", "working memory touches the zero page or the stack"),
        ("WORK=0x0100", "working memory touches the zero page or the stack"),
        ("TT=0x0000 TT_KB=2", "transposition table touches the zero page or the stack"),
        ("TT=0x0100", "transposition table touches the zero page or the stack"),
        # The first and the last page of each: code, the room of game.s, book.
        ("WORK=0x1100", "working memory and the image overlap"),
        ("WORK=0x5700", "working memory and the image overlap"),
        ("WORK=0x7F00", "working memory and the image overlap"),
        ("WORK=0x8000 BOOK=1", "working memory and the image overlap"),
        ("WORK=0x8700 BOOK=1", "working memory and the image overlap"),
        ("TT=0x1100", "transposition table and the image overlap"),
        ("TT=0x1900 TT_KB=2", "transposition table and the image overlap"),
        ("TT=0x7F00", "transposition table and the image overlap"),
        ("TT=0x8700 BOOK=1 TT_KB=2", "transposition table and the image overlap"),
        ("TT=0x8000", "transposition table and working memory overlap"),
        ("TT=0x8F00", "transposition table and working memory overlap"),
        ("WORK=0x8900 TT=0x8000", "transposition table and working memory overlap"),
        ("WORK=0x8700 TT=0x8000 TT_KB=2", "transposition table and working memory overlap"),
    ]
    for (variables, message), said in zip(cases, builds(tmp_path, image,
                                                       [variables.split() for variables, _ in cases])):
        assert message in said, variables


def test_without_a_table_its_place_does_not_matter(image, tmp_path):
    for name in ("gen_tables", "tables.s", "constants.inc"):
        shutil.copy2(image.parent / name, tmp_path)
    made = make("image", f"IMAGE={tmp_path}", "TT_KB=0", "TT=0x2100")
    assert made.returncode == 0 and (tmp_path / "core.bin").exists(), made.stdout + made.stderr


@of_the_network
def test_weights_that_break_an_assumption_are_refused(tmp_path):
    """A new network has to fit what make takes for granted."""
    text = (ROOT / "model/curve_weights.h").read_text()
    head, rows = text.split("WEIGHT[768][8] = {\n")
    rows, tail = rows.split("\n};", 1)
    rows = [[int(n) for n in re.findall(r"-?\d+", row)] for row in re.findall(r"\{(.*?)\}", rows)]
    assert len(rows) == 768 and all(len(row) == 8 for row in rows)

    def refusal(name, changes, bias=0, curve=0):
        changed = [list(row) for row in rows]
        for index, value in changes:
            changed[index] = [value] * 8
        end = tail.replace("OUTPUT_BIAS = ", f"OUTPUT_BIAS = {bias} + ")
        end = end.replace("254, 254, 254", f"{254 - curve}, 254, 254", 1)     # unit 0 at -128
        (tmp_path / name).mkdir()
        (tmp_path / name / "curve_weights.h").write_text(
            head + "WEIGHT[768][8] = {\n" + "".join(f"{{{','.join(map(str, row))}}},\n" for row in changed)
            + "};" + end)
        built = subprocess.run(["cc", "-std=c99", f"-I{tmp_path / name}", f"-I{ROOT / 'build'}",
                                ROOT / "src/gen_tables.c", "-o", tmp_path / name / "gen"],
                               capture_output=True, text=True)
        assert built.returncode == 0, built.stderr
        made = subprocess.run([tmp_path / name / "gen", "tables"], capture_output=True, text=True)
        return made.returncode, made.stderr

    def both(piece, square, value):         # in the view of its own side and in the other's
        return [(64 * piece + square, value), (384 + 64 * piece + (square ^ 56), value)]

    pawn, knight, queen = 0, 1, 4
    e5, d5, d6 = 36, 35, 43
    assert refusal("same", []) == (0, "")
    status, said = refusal("limit", [], -9000)
    assert status == 1 and "against a bare king" in said
    status, said = refusal("response", [], curve=1)
    assert status == 1 and "a response still changes below" in said
    for name, changes, what in (
            ("range", both(knight, 0, -128), "a weight is -128"),
            ("capture", both(knight, 20, 127) + both(knight, 30, -127), "in a capture"),
            ("promotion", [change for square in range(64)
                           for change in both(pawn, square, -60) + both(queen, square, 70)],
             "in a promotion"),
            # a7xb8q, when only the pawn's side sees the files exchanged: 8 units of each side. All else is 0.
            ("one view", [(i, 0) for i in range(768)] + [
                (64 * pawn + 55, -60), (64 * queen + 62, 60), (384 + 64 * knight + 62, -20),
                (384 + 64 * pawn + 8, -60), (384 + 64 * queen + 1, 60), (64 * knight + 1, -20)], "in a promotion"),
            ("own side", [(i, 0) for i in range(768)] + [(64 * pawn + 48, -60), (64 * queen + 56, 70)],
             "in a unit of its own side"),
            ("en passant", both(pawn, d6, 60) + both(pawn, e5, -60) + both(pawn, d5, -60)
             + both(pawn, d5 ^ 56, -60), "in an en passant capture")):
        status, said = refusal(name, changes)
        assert status == 1 and what in said, (name, said)


def test_a_region_over_its_limit_does_not_link(image, tmp_path):
    cases = [
        ("attack.s", ".space 14336", "code and fixed tables exceed 14336 bytes"),
        ("attack.s", '.section .eval,"a"\n.space 8193', "evaluation data exceeds 8192 bytes"),
        ("game.s", ".space 1024", "the interface for a game exceeds 2045 bytes"),
        ("book.s", '.section .book,"a"\n.space 8', "the book exceeds 2048 bytes"),
        ("fen.s", "beq move_legal", "R_MOS_PCREL_8 out of range"),
        ("layout.inc", "zp one_more, 33", "zero page exceeds 96 bytes"),
    ]
    variables = []
    for i, (file, line, _) in enumerate(cases):
        source = tmp_path / f"source{i}"
        shutil.copytree(ROOT / "src", source)
        text = (source / file).read_text()
        if file == "layout.inc":
            end = "; end of zero page\n"
            assert end in text
            text = text.replace(end, line + "\n" + end)
        else:
            text += line + "\n"
        (source / file).write_text(text)
        variables.append([f"ASM={source}"] + ["BOOK=1"] * (file == "book.s"))
    for (_, line, message), said in zip(cases, builds(tmp_path, image, variables)):
        assert message in said, line


def test_the_image_can_be_placed_elsewhere(other_tables, tmp_path):
    """Other addresses and sizes, the same answers."""
    program, placed = other_tables[2]
    (tmp_path / "positions").write_text("\n".join(POSITIONS[:4]) + "\n")
    result = shadow(placed, tmp_path / "positions", 200, program=program)
    assert result.returncode == 0, result.stderr
    result = shadow(placed, "games", 5, program=program)
    assert result.returncode == 0, result.stderr
