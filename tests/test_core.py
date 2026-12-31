"""The finished 6502 core plays exactly as the model does: whole searches. Longer: make test-exact."""
import itertools
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor

import chess
import pytest

import test_embed
from exact import CALL, CLOCK_100, CROWDED, LATE, NODES, add_up, ask, compare, fens, game, report, try_fens
from test_shadow import BUILD, CLASSIC, MADE, MODEL, ROOT, MOST_MOVES, POSITIONS, RARE_LINES, altered, bare_kings, make, symbols

# Nf7 mates at 100 half-moves; with 330 moves of storage Black's queens have no room, and it is a draw.
MATE_AT_100 = "fen 2qqQ1qk/q1R3nr/rqb5/1qn1N3/1q1qb1q1/8/8/2K5 w - - 99 1"
NO_ROOM = "fen k5q1/8/8/3nn2B/4K3/b4R1b/1r6/5q2 b - - 91 101"
# A node in check at 100 half-moves has made its moves when the first that is legal shows that it is a draw.
NEAR_100 = ["fen 4R3/p2r1p2/1pk3p1/2p5/2P2p2/1P6/P4PP1/6K1 b - - 97 100",
            "fen 1k6/1p6/2nr4/p1R3R1/P2pP3/8/2P3PP/6K1 w - - 97 100", "fen 8/8/8/2K5/8/8/8/R3rk2 w - - 96 100"]
# With 8,000 nodes: a list of losing captures runs over a page of storage, and a node has no room for its moves.
FULL_LISTS = ["fen 2R5/1b1K2Q1/5Br1/4r3/1q6/5Q2/6R1/1q2k3 w - - 0 1", MOST_MOVES,
              "fen 8/QRQ2Q1K/7Q/8/2q5/1R5Q/1Q6/B1QBk3 w - - 96 100"]       # and there in check at 100 half-moves
# A pass where the evaluation has no room any more to note what it changes.
DEEP_PASS = "fen 3q1Q1B/q6P/2kpR3/3q3P/2p2p2/PQB2p2/q1pn4/KQ3Qr1 w - - 0 1"
# Many captures and promotions at the root: 81,000 and 80,000 cycles to its first legal move.
PAWNS = ["fen 1BQ1b3/PPPPPPPP/6K1/8/3n3r/r1n2RNB/pppppppp/1q1R1bNk b - - 0 1",
         "fen 1Q1r1BnK/PPPPPPPP/R1N2rnb/3N3R/8/6k1/pppppppp/1bq1B3 w - - 0 1"]
FAULTS = [("MARGIN_LOW", 0, 4, POSITIONS[:60]),
          ("table_clock", 1, 100 ^ 101, [CLOCK_100])]       # a score from the table at 100 half-moves


def agrees(result, lines):
    assert result.returncode == 0, result.stderr
    assert result.stdout.count("before") == lines


@pytest.fixture(scope="module")
def image():
    made = make("image", f"{MADE}/core_sim", MODEL.relative_to(ROOT))
    assert made.returncode == 0, made.stdout + made.stderr
    return BUILD / "core"


def test_it_searches_as_the_model_does(image):
    """60 positions of games, then some that games seldom show, and 10 with memory full of 0. A callback that
    leaves junk in the registers changes nothing."""
    jobs = [(POSITIONS[:180:6], "200", 0xAA, 0), (POSITIONS[3:180:6], "200", 0x55, CALL),
            (RARE_LINES[::3] + bare_kings(8, 3) + [MOST_MOVES], "1,2,3,60", 0xAA, 0),
            (RARE_LINES[1::3] + bare_kings(8, 4) + [MOST_MOVES], "1,2,3,60", 0xAA, CALL),
            ([*NEAR_100, CLOCK_100], "2000", 0xAA, 0), (FULL_LISTS, "8000", 0xAA, 0),
            ([DEEP_PASS], "15000", 0xAA, 0), (POSITIONS[5:180:18], "200", 0x00, 0)]
    with ThreadPoolExecutor() as pool:
        results = list(pool.map(lambda i: compare(image, *jobs[i][:2], f"test{i}", jobs[i][2],
                                                  call=jobs[i][3]), range(len(jobs))))
    for (lines, *_), result in zip(jobs, results):
        agrees(result, len(lines))
        stack, polls = map(int, re.search(r"^stack (\d+) polls (\d+)", result.stdout, re.M).groups())
        assert stack <= 48 and polls <= 50000


def both(image, lines, program="core_sim"):
    """The core's answers, which but for the cycles are the model's."""
    core = ask([BUILD / program, image], lines)
    assert [answer.split(" cycles")[0] for answer in core] == ask([MODEL], lines)
    return core


def test_node_and_depth_limits(image):
    lines = []
    for position in [*POSITIONS[:3], "fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", "fen 7k/6Q1/6K1/8/8/8/8/8 b - - 0 1"]:
        lines += ["new", f"position {position}"]
        lines += [f"go nodes {n}" for n in (1, 2, 3)] + [f"go nodes 0 depth {n}" for n in (1, 2, 3)]
    # The count goes up to 0, and with these limits over its second and third byte among the first nodes.
    lines += ["new", f"position {POSITIONS[0]}"] + [f"go nodes {n} depth 3" for n in (65600, 16777300)]
    core = both(image, lines)
    assert core[18].startswith("move 0000 score 0 nodes 0 depth 0")
    assert core[24].startswith("move 0000 score -30000 nodes 0 depth 0")


def test_a_game_with_what_the_searches_before_left(image):
    lines, moves = ["new"], []
    for _ in range(20):
        lines += ["position startpos" + " moves " * bool(moves) + " ".join(moves), "go nodes 250"]
        moves.append(ask([MODEL], lines)[-1].split()[1])
    both(image, lines)


# BASE, and what else is given; WORK and TT where they have to be then.
PLACES = {"low": ("BASE=0x0900", 0x6900, 0x7900), "usual": ("BASE=0x2000", 0x8000, 0x9000),
          "apart": ("BASE=0x4000 WORK=0x3000 TT=0xC000", 0x3000, 0xC000),
          "tight": ("WORK=0x1000 TT=0x8000", 0x1000, 0x8000),
          "after": ("BASE=0x0A00 WORK=0x7000", 0x7000, 0x8000)}


@pytest.fixture(scope="module")
def whole_game(image):
    """The model against itself, as the lines of the protocol."""
    moves = game("e2e4")
    assert len(moves) > 60
    return ["new"] + [line for n in range(len(moves)) for line in
                      ("position startpos" + " moves " * bool(n) + " ".join(moves[:n]), "go nodes 40")]


def test_it_plays_the_same_wherever_it_is(image, whole_game, tmp_path):
    """A whole game, and games with their moves taken back. core_sim watches every access to memory, the stack and
    the I flag. And again with an interrupt every 1,000 cycles, in which nothing changes, not even the cycles."""
    def run(job):
        name, zp = job
        variables, work, table = PLACES[name]
        where = tmp_path / f"{name}{zp}"
        made = make("image", f"IMAGE={where}", f"ZP={zp}", *variables.split())
        assert made.returncode == 0, made.stdout + made.stderr
        assert (where / "core.bin").read_bytes()[0x27:0x2D] == bytes([0, work >> 8, 0, table >> 8, 16, zp])
        core = both(where / "core", whole_game)
        assert ask([BUILD / "core_sim", where / "core"], whole_game, 1000) == core
        lines = test_embed.games(zp, 4, 40)
        played = test_embed.play(where / "core", where / "games", lines)
        assert test_embed.play(where / "core", where / "games", lines, 1000) == played
    with ThreadPoolExecutor() as pool:
        list(pool.map(run, itertools.product(PLACES, (0x02, 0xA0))))


ELSEWHERE = ("BASE=0x3800", "WORK=0xC000", "TT=0x1000", "ZP=0x90", "BOOK=1")


def test_the_host_interface(image, tmp_path):
    """All that core_sim.c checks of it, see check_host, side by side: in the usual place with interrupts, elsewhere
    with a book that is not asked for, and with one that is asked in vain."""
    def run(name, variables, environment):
        where = tmp_path / name
        made = make("image", f"IMAGE={where}", *variables)
        assert made.returncode == 0, made.stdout + made.stderr
        return subprocess.run([BUILD / "core_sim", where / "core", "--host"], env={**os.environ, **environment},
                              capture_output=True, text=True)
    with ThreadPoolExecutor() as pool:
        environments = {"TICK": "1000"}, {}, {"FLAGS": "1"}
        results = pool.map(run, ("usual", "elsewhere", "book"), ((), ELSEWHERE, ("BOOK=1", "TT=0xC000")), environments)
        for environment, result in zip(environments, results):
            assert result.returncode == 0, result.stderr
            assert result.stdout.count("stops") == 2 and "cancelled 200 " in result.stdout
            if "TICK" in environment:
                test_embed.check_interrupts(result.stderr, int(environment["TICK"]))


def test_a_host_sees_every_iteration_and_may_spend_time_unevenly(image):
    """Looked at between any two instructions, so in the middle of a report too, and by hosts that look every so many
    cycles and may miss an iteration. In the last two positions a score falls by 31 to 40, which decides."""
    endings = ["fen 7k/8/8/8/8/p1p5/P1P5/K7 w - - 98 80", "fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1",
               "fen 7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", *NEAR_100, *RARE_LINES[::8]]
    jobs = [(POSITIONS[part::12], "300,1500,600") for part in range(6)]
    jobs += [(endings, "700,60"), ([POSITIONS[30], POSITIONS[46]], "300")]
    with ThreadPoolExecutor() as pool:
        some = list(pool.map(lambda i: report(image, *jobs[i], f"reports{i}"), range(len(jobs))))
    n = add_up(some)
    assert n["positions"] == sum(len(lines) for lines, _ in jobs) and n["deepest"] == 32, n
    assert n["iterations"] > 2 * n["positions"] and n["troubles"] >= 3, n
    assert min(n["shorter"], n["at_report"]) > 30 and n["longer"] > 15 and n["cut"] < 5, n
    assert all(n[f"every_{k}"] > 20 * n["iterations"] for k in (1009, 16421, 100003)), n


def test_texts_of_positions(image, tmp_path):
    path = tmp_path / "texts"
    path.write_text("\n".join(fens()) + "\n")
    result = try_fens(image, path, 40)
    assert result.returncode == 0, result.stderr
    texts, taken, made, made_taken = map(int, re.findall(r"\d+", result.stdout))
    assert texts > 200 and taken > 100 and made == 40 * texts and made_taken > 100


def test_the_stop_flag_does_not_wait(image):
    """From the call to the return, and with the node limit of real play; with a callback and without, side by
    side, and the lines in two parts."""
    lines = [*PAWNS, *CROWDED, MOST_MOVES]
    jobs = [(lines[part::2], call) for part in range(2) for call in (0, CALL)]
    with ThreadPoolExecutor() as pool:
        results = pool.map(lambda i: compare(image, jobs[i][0], str(NODES), f"stop{i}", 0xAA, call=jobs[i][1]),
                           range(len(jobs)))
        for (some, _), result in zip(jobs, results):
            agrees(result, len(some))
            assert int(re.search(r"polls (\d+)", result.stdout)[1]) <= 50000


@pytest.mark.parametrize("position", [POSITIONS[1], PAWNS[0], CROWDED[0], MOST_MOVES])
def test_a_stop_after_some_cycles(image, position):
    lines = ["new", f"position {position}"]
    limits = (1, 20000, 60000, 300000, 1000000)
    answers = [a.split() for a in ask([BUILD / "core_sim", image],
                                      lines + [f"go nodes 0 cycles {c}" for c in limits]
                                      + [f"go nodes 0 calls {n}" for n in (1, 2, 30, 300)])]
    board = chess.Board()
    if position.startswith("fen "):
        board = chess.Board(position[4:])
    else:
        for move in position.split()[2:]:
            board.push_uci(move)
    for limit, answer in zip(limits, answers):
        assert 0 <= int(answer[9]) - limit <= (100000 if limit < 100000 else 50000), answer
    for answer in answers:
        board.parse_uci(answer[1])                  # raises if it is not legal


@pytest.mark.parametrize("position", LATE)
def test_a_stop_before_a_legal_move_is_known(image, position):
    """It has no bound, but from the move on core_sim allows 100,000 cycles, as anywhere."""
    lines = ["new", f"position {position}"] + [f"go nodes 0 cycles {c}" for c in (1, 50000, 150000, 400000)]
    answers = [a.split() for a in ask([BUILD / "core_sim", image], lines + ["go nodes 0 calls 1"])]
    for answer in answers:
        chess.Board(position[4:]).parse_uci(answer[1])
    assert 100000 < int(answers[0][11]) <= 314000


@pytest.mark.parametrize("name, variables", [("tt0", ("TT_KB=0",)), ("tt2", ("TT_KB=2",)), ("small", ("STORAGE_MOVES=330",)),
                                             *[("tt12", ("TT_KB=12", "ROMS=0", "TT=0xC000"))] * CLASSIC])
def test_other_sizes(tmp_path, name, variables):
    made = make("image", f"{MADE}/core_sim-{name}", f"IMAGE={tmp_path}", *variables)
    assert made.returncode == 0, made.stdout + made.stderr
    lines = [MATE_AT_100, *POSITIONS[1:200:20], *RARE_LINES[40:50]]
    agrees(compare(tmp_path / "core", lines, "100", name, 0xAA, f"core_sim-{name}"), len(lines))
    if name == "small":
        # Nodes without room for their moves, whose accumulators still wait.
        agrees(compare(tmp_path / "core", [NO_ROOM], "3000", "no_room", 0xAA, "core_sim-small"), 1)
        answer, = ask([BUILD / "core_sim-small", tmp_path / "core"],
                      ["new", f"position {MATE_AT_100}", "go nodes 0 depth 1"])
        assert "score 0 " in answer                 # with room it is 29999


@pytest.mark.parametrize("name, offset, change, lines", FAULTS)
def test_a_wrong_byte_is_noticed(image, tmp_path, name, offset, change, lines):
    copy = altered(image, tmp_path, symbols(image)[name] + offset, change)
    result = compare(copy, lines, "300", name, 0xAA)
    assert result.returncode == 1 and "the core differs from the model" in result.stderr


def test_a_read_of_rom_is_noticed(image, tmp_path):
    """Two instructions are excused, which only skip the next: see read_byte in core_sim.c. A third is not, also a
    BIT: here the one before lda #BAD_MOVE reads $B2A9."""
    copy = altered(image, tmp_path, symbols(image)["no_take_back"] - 2, 0xB0)
    result = compare(copy, POSITIONS[1:2], "20", "rom", 0xAA)
    assert result.returncode == 1 and "a read of b2a9 from " in result.stderr
