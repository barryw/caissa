"""The finished 6502 core against the model in whole searches, and what a search costs.

    python3 tests/exact.py           1,200 positions, with both memory fills, the second time with a
                                    callback, texts for set_fen, 200 games of up to 300
                                    half-moves with every move taken back, and the whole opening
                                    book, made again and asked; the positions
                                    again with tables of 0 and 2 KB, with Classic of 12 KB; and what a search reports after
                                    each iteration, with uneven time by nodes; make test-exact
    python3 tests/exact.py measure   nodes in the time of a move in the 1,000 positions of games

1,000 positions are from games that the model plays against itself from openings_selfplay.txt,
searched with the node limit of real play. 200 are chosen for what games seldom show: 198 with 1, 50,
300 and 5,000 nodes in turn and again with the limit of real play, two with 40,000, which reach the
last ply. Before each comes the search the same side made two moves earlier. Ends with an error at
the first difference in move, score, nodes, depth, killers, history, table or position.
"""
import itertools
import os
import re
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from random import Random

import chess

import test_embed
from test_shadow import BUILD, CLASSIC, EVAL, MADE, MODEL, ROOT, EQUALS, MOST_MOVES, PERFT, POSITIONS, RARE_LINES, bare_kings, make

NODES = 4100            # about what 13,900,000 cycles allow in core-speed; in a match, with interrupts
                        # and the cycles of make, it was 3,979
CYCLES = 14_000_000
RESERVE = 100_000       # the match driver sets the stop flag so much earlier
CALL = 16               # cycles of the callback, about those of a host that reads the KERNAL's clock
PARTS = 8
WORKERS = int(os.environ.get("WORKERS", PARTS))
FILES = ROOT / ("build/exact" if EVAL == "curve" else f"build/{EVAL}/exact")


def ask(program, lines, tick=0):
    """The answers; with an interrupt every so many cycles, if tick is not 0."""
    result = subprocess.run(program, input="\n".join(lines) + "\n", env={**os.environ, "TICK": str(tick)},
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    if tick:
        test_embed.check_interrupts(result.stderr, tick)
    return result.stdout.splitlines()


def game(opening):
    """Moves of a game of the model against itself, up to 160."""
    model = subprocess.Popen([MODEL], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             text=True)
    board, moves = chess.Board(), opening.split()
    for move in moves:
        board.push_uci(move)
    while len(moves) < 160 and not board.is_game_over(claim_draw=True):
        model.stdin.write(f"position startpos moves {' '.join(moves)}\ngo nodes 500\n")
        model.stdin.flush()
        moves.append(model.stdout.readline().split()[1])
        board.push_uci(moves[-1])
    model.stdin.close()
    model.wait()
    return moves


def from_games(count):
    openings = (ROOT / "tools/match/openings/openings_selfplay.txt").read_text().splitlines()
    with ThreadPoolExecutor(WORKERS) as pool:
        games = list(pool.map(game, openings[::len(openings) // 100][:100]))
    random, lines = Random(8), {}                   # a dict, to have no position twice
    for moves in itertools.cycle(games):
        lines["startpos moves " + " ".join(moves[:random.randrange(6, len(moves))])] = None
        if len(lines) == count:
            return list(lines)


# Endless checks, and what reaches the last ply when it is searched long enough: two kings shut in, who
# need not repeat for 32 half-moves.
CHECKS = ["fen 2q4k/1p2P3/8/3K4/4Q3/8/8/8 w - - 0 1", "fen 8/K1p5/8/1k5q/8/3Q4/1P6/R7 b - - 0 1",
          "fen 8/4Q1R1/8/P7/8/8/3p1k1q/2K5 w - - 0 1", "fen K7/8/4P3/6p1/8/8/8/1kq2Q2 b - - 0 1"]
# After two moves there and back, a position with a check at 100 half-moves is in the table from
# before, with a score.
CLOCK_100 = "fen 8/8/8/8/8/3k4/5Q2/2K5 w - - 93 100 moves f2f1 d3c3 f1f2 c3d3"
# With one look at the stop flag for each move made, the longest time between two was 59,000 and 55,000
# cycles in the first two of these. The third has now the longest of 800 like them.
CROWDED = ["fen q2Q1N1k/1nBP1b2/q3qnPN/q1r1RN1P/N1NB4/K1nqB1R1/Qnrb4/2br4 b - - 0 1",
           "fen 1kqrBr2/2qPq2P/QB2NN2/1pbn2NK/qn2PQ2/nq4RP/1b1P1q2/4QbR1 w - - 0 1",
           "fen 1rQ2qnQ/nbqqbn1K/1P5Q/4qN1Q/1RR1N2R/1Bq3qP/1k2br1Q/1B1Qq3 b - - 0 1"]
# The first legal move comes late, and with it the end of a search that is told to end: after 275,000, 111,000
# and 314,000 cycles. The first has one legal move, in double check; the third no game reaches.
LATE = ["fen 2bQrB2/QB3r1P/Pq5P/1Pq2Rk1/3NR3/2nKn2b/pppppp1p/1BBN2N1 b - - 0 1",
        "fen Nq1R1N1R/2q1BPK1/1q5B/bn1n1rB1/p3qB1r/1nPkB3/QPp2P2/1n2bbB1 b - - 0 1",
        "fen 1n1q1b1b/P1PRP1P1/2NQp3/n1bQrQ2/1Q1b3R/1pQN1pB1/4K1kp/2n1brB1 w - - 0 1"]
SHUT_IN = [f"fen {board.fen()}" for board in
           (chess.Board("k7/8/p1p1p1p1/P1P1P1P1/8/p1p1p1p1/P1P1P1P1/K7 w - - 0 1"),
            chess.Board("k7/8/p1p1p1p1/P1P1P1P1/8/p1p1p1p1/P1P1P1P1/K7 w - - 0 1").mirror())]


def directed():
    lines = [f"fen {fen}" for fen, _ in PERFT] + [MOST_MOVES, CLOCK_100, *CROWDED] + CHECKS + EQUALS + RARE_LINES
    lines += bare_kings(40, 5)
    for clock in range(68, 101):                    # drawn soon, or now
        board = chess.Board()
        for move in POSITIONS[clock].split()[2:]:
            board.push_uci(move)
        board.halfmove_clock, board.fullmove_number = clock, 100
        lines.append(f"fen {board.fen()}")
    there, back = "g1f3 g8f6", "f3g1 f6g8"
    for n in range(1, 8):                           # a repetition is near
        lines.append("startpos moves " + " ".join([there, back] * 4).rsplit(" ", n)[0])
    queens = "fen q5k1/5ppp/8/8/8/8/5PPP/Q5K1 w - - 0 1 moves a1b1 a8b8 b1a1 b8a8"
    lines += [queens, queens + " a1b1", queens + " a1b1 a8b8"]
    lines = list(dict.fromkeys(lines + POSITIONS))[:200 - len(SHUT_IN)]
    assert POSITIONS[0] in lines
    return lines


def compare(image, lines, nodes, name, fill, program="core_sim", call=0):
    """Searches the lines with both, with a callback of so many cycles if call is not 0. Returns what
    core_sim prints."""
    FILES.mkdir(parents=True, exist_ok=True)
    path = FILES / name
    path.write_text("\n".join(lines) + "\n")
    return subprocess.run([BUILD / program, image, "--compare", path, nodes], env={**os.environ, "FILL": str(fill), "CALL": str(call)},
                          capture_output=True, text=True)


def model_fens(lines):
    """The positions of lines, as texts."""
    texts = []
    for line in lines:
        board = chess.Board()
        for move in line.split()[2:]:
            board.push_uci(move)
        texts.append(board.fen(en_passant="fen"))
    return texts


def fens():
    """Texts for set_fen: those of test_position.c, good and bad, and rare positions."""
    source = (ROOT / "tests/test_position.c").read_text()
    strings = re.findall(r'"([^"\n]*)"', source)
    empty = "4k3/8/8/8/8/8/8/4K3 w - - "
    texts = [""] + [s for s in strings if s.count("/") >= 6 and "%" not in s]
    texts += [empty + s for s in strings if re.fullmatch(r"\d+ \d+", s)]
    texts += [empty + "0" * n + " 1" for n in (100, 226, 227, 228, 229, 300)]       # over 255 is too long
    for men in (s for s in strings if re.fullmatch("[PNBRQ]{8,}", s)):              # material
        ranks = [f"{part}{8 - len(part) or ''}" for part in (men[:8], men[8:])]
        for fen in (f"4k3/8/8/{ranks[0]}/{ranks[1]}/8/8/4K3 {side} - - 0 1" for side in "wb"):
            texts += [fen, fen.split(" ")[0].swapcase() + fen[fen.index(" "):]]
    texts += [line[4:].split(" moves")[0] for line in [MOST_MOVES, *RARE_LINES] if line.startswith("fen ")]
    texts += [fen for fen, _ in PERFT]
    texts.append("4k3/8/8/8/4pP2/8/8/4K3 b - - 0 1")        # "-" is ASCII $2D, which looks like a square by f3
    texts.append("4k3/8/8/8/8/p8ppppppp/4K3 w - - 0 1")     # 16 squares between two strokes
    return list(dict.fromkeys(texts))


def report(image, lines, nodes, name):
    """What core_sim --reports counts: see check_reports and check_uneven there."""
    FILES.mkdir(parents=True, exist_ok=True)
    path = FILES / name
    path.write_text("\n".join(lines) + "\n")
    result = subprocess.run([BUILD / "core_sim", image, "--reports", path, nodes], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    words = result.stdout.split()
    return dict(zip(words[::2], map(int, words[1::2])))


def add_up(parts):
    return {key: (max if key == "deepest" else sum)(part[key] for part in parts) for key in parts[0]}


def try_fens(image, path, count):
    """Every text of the file and count made from each by chance: the core takes what the model takes."""
    return subprocess.run([BUILD / "core_sim", image, "--fen", path, str(count)],
                          capture_output=True, text=True)


def spread(name, numbers):
    cuts = statistics.quantiles(numbers, n=20)
    print(f"{name}: median {statistics.median(numbers):.0f}, mean {statistics.mean(numbers):.0f}, "
          f"5% {cuts[0]:.0f}, 95% {cuts[-1]:.0f}")


def measure(games, limit):
    """Without the model beside it, the time runs out and the search ends."""
    def run(lines):
        commands = []
        for line in lines:
            commands += ["new", f"position {line.rsplit(' ', 2)[0]}", f"go nodes 0 cycles {limit}",
                         f"position {line}", f"go nodes 0 cycles {limit}"]
        return ask([BUILD / "core_sim", BUILD / "core"], commands)[1::2]
    with ThreadPoolExecutor(WORKERS) as pool:
        answers = [a.split() for part in pool.map(run, (games[i::WORKERS] for i in range(WORKERS)))
                   for a in part]
    spread(f"nodes, stop flag set after {limit} cycles", [int(a[5]) for a in answers])
    spread("depth", [int(a[7]) for a in answers])
    print("most cycles past the limit:", max(int(a[9]) for a in answers) - limit)


def main():
    made = make("image", f"{MADE}/core_sim", MODEL.relative_to(ROOT))
    assert made.returncode == 0, made.stdout + made.stderr
    games = from_games(1000)
    if sys.argv[1:] == ["measure"]:
        for limit in (CYCLES, CYCLES - RESERVE):
            measure(games, limit)
        return
    with_book = FILES / "book"
    # Below ROOT, where make runs: a path with a space in it cannot be a target.
    made = make("image", f"IMAGE={with_book.relative_to(ROOT)}", "BOOK=1", "TT=0xC000")
    assert made.returncode == 0, made.stdout + made.stderr
    if test_embed.make_book.pack(test_embed.make_book.build(workers=WORKERS)) != test_embed.BOOK.read_bytes():
        sys.exit(f"{test_embed.BOOK.name} is not what tools/train/make_book.py makes")
    jobs = [(part, fill) for fill in (0xAA, 0x55) for part in range(PARTS + 3)]
    # The other tables: every position once each, one of them with the callback.
    sizes = {}
    for size, fill in ((0, 0xAA), (2, 0x55), *[(12, 0xAA)] * CLASSIC):
        made = make("image", f"{MADE}/core_sim-tt{size}", f"IMAGE={(FILES / f'image-tt{size}').relative_to(ROOT)}",
                    f"TT_KB={size}", *(("TT=0xC000", "ROMS=0") if size == 12 else ()))
        assert made.returncode == 0, made.stdout + made.stderr
        sizes[size] = [(part, fill, size) for part in range(PARTS + 3)]
    texts = FILES / "texts"
    FILES.mkdir(parents=True, exist_ok=True)
    texts.write_text("\n".join(fens() + model_fens(games[::10])) + "\n")

    def run(job):
        part, fill, size = (*job, 4)[:3]
        lines, nodes = [*((games[i::PARTS], str(NODES)) for i in range(PARTS)),
                        (directed(), "1,50,300,5000"), (directed(), str(NODES)), (SHUT_IN, "40000")][part]
        image, program = (BUILD, "core_sim") if size == 4 else (FILES / f"image-tt{size}", f"core_sim-tt{size}")
        return compare(image / "core", lines, nodes, f"{part}-{fill:02x}-tt{size}", fill, program, CALL * (fill == 0x55))
    with ThreadPoolExecutor(WORKERS) as pool:
        tried = pool.submit(try_fens, BUILD / "core", texts, 1000)
        embedded = [pool.submit(test_embed.play, BUILD / "core", FILES / f"games{i}", test_embed.games(i, 10))
                    for i in range(100, 120)]
        asked = pool.submit(test_embed.ask_the_book, with_book / "core", 1)
        others = {size: pool.map(run, some) for size, some in sizes.items()}
        reported = [pool.submit(report, BUILD / "core", lines[i::PARTS], nodes, f"reports-{nodes}-{i}")
                    for lines, nodes in ((games, str(NODES * 9 // 10)), (directed(), "60,700,2500"))
                    for i in range(PARTS)]
        results = list(pool.map(run, jobs))
        others = {size: list(some) for size, some in others.items()}
    for result in [tried.result(), *results, *itertools.chain(*others.values())]:
        if result.returncode:
            sys.exit(result.stderr)
    def of_games(fill):
        """Output, then nodes, cycles and cycles before the first move of each counted search."""
        text = "".join(r.stdout for job, r in zip(jobs, results) if job[0] < PARTS and job[1] == fill)
        found = re.findall(r"^nodes (\d+) cycles (\d+) before (\d+)$", text, re.M)
        return text, [[int(n) for n in line] for line in found]
    text, searches = of_games(0xAA)
    nodes, cycles, before = (sum(column) for column in zip(*searches))
    everything = "".join(r.stdout for r in results)
    ends = [[int(n) for n in line] for line in
            re.findall(r"^stack (\d+) polls (\d+) ply (\d+)$", everything, re.M)]
    stack, polls, ply = (max(column) for column in zip(*ends))
    assert len(searches) == 1000 and everything.count("before") == 2 * (1000 + 198 * 2 + 2)
    calls = {}                      # over both searches of every line, so by the node of both
    for name, *numbers in re.findall(r"^call (\w+) calls (\d+) cycles (\d+) most (\d+)$", text, re.M):
        n, total, most = map(int, numbers)
        old = calls.get(name, (0, 0, 0))
        calls[name] = old[0] + n, old[1] + total, max(old[2], most)
    both = sum(map(int, re.findall(r"^all nodes (\d+)", text, re.M)))
    all_cycles = sum(map(int, re.findall(r"^all nodes \d+ cycles (\d+)", text, re.M)))
    print(f"{'':20}{'calls/node':>11}{'cycles':>9}{'per node':>10}{'most':>8}")
    for name, (n, total, most) in sorted(calls.items(), key=lambda item: -item[1][1]):
        print(f"{name:20}{n / both:11.4f}{total / n:9.1f}{total / both:10.1f}{most:8}")
    inside = all_cycles - sum(total for _, total, _ in calls.values())
    print(f"{'search.s itself':20}{'':20}{inside / both:10.1f}")
    print(f"{'all':20}{'':20}{all_cycles / both:10.1f}")
    print(f"counted searches: {cycles / nodes:.1f} cycles a node, {before / len(searches):.0f} of a search "
          "before its first move")
    spread("cycles a node by search", [c / n for n, c, _ in searches if n > 1000])
    nodes, cycles, _ = (sum(column) for column in zip(*of_games(0x55)[1]))
    print(f"with a callback of {CALL} cycles and a time: {cycles / nodes:.1f} cycles a node")
    print(tried.result().stdout.strip())
    played = [future.result() for future in embedded]
    states = [sum(p[3][i] for p in played) for i in range(7)]
    print(f"{sum(p[0] for p in played)} games with take-back, {sum(p[1] for p in played)} moves, "
          f"{sum(p[2] for p in played)} searches, positions by state {states}")
    print(f"take-back {max(p[4] for p in played)} cycles, {max(p[5] for p in played)} between two calls; "
          f"make {max(p[6] for p in played)}, state {max(p[7] for p in played)}; stack {max(p[8] for p in played)}")
    assert sum(p[0] for p in played) == 200 and all(states)
    seen = add_up([future.result() for future in reported])
    print("reports and uneven time:", ", ".join(f"{key} {n}" for key, n in seen.items()))
    assert seen["positions"] == 1200 - len(SHUT_IN) and seen["iterations"] > 4500 and seen["troubles"] > 150
    assert seen["shorter"] > 700 and seen["longer"] > 400 and seen["at_report"] > 900 and seen["cut"] < 5
    assert all(seen[f"every_{k}"] > 20 * seen["iterations"] for k in (1009, 16421, 100003))
    print("book:", asked.result().strip().replace("\n", "; "))
    print(f"stack {stack} bytes, {polls} cycles without a look at the stop flag, highest ply {ply}")
    assert stack <= 48 and polls <= 50000 and ply == 32
    print("1200 positions with fills 0xAA and 0x55: no difference")
    for size, some in others.items():
        text = "".join(r.stdout for r in some)
        assert text.count("before") == 1000 + 198 * 2 + 2
        nodes, cycles = (sum(map(int, column)) for column in
                         zip(*re.findall(r"^nodes (\d+) cycles (\d+)", "".join(r.stdout for r in some[:PARTS]), re.M)))
        ends = re.findall(r"^stack (\d+) polls (\d+)", text, re.M)
        stack, polls = (max(map(int, column)) for column in zip(*ends))
        assert stack <= 48 and polls <= 50000
        print(f"1200 positions with a table of {size} KB: no difference; {cycles / nodes:.1f} cycles a node, "
              f"stack {stack} bytes, {polls} cycles without a look at the stop flag")


if __name__ == "__main__":
    main()
