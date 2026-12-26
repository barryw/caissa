import hashlib
import json
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "match"))
import engines  # noqa: E402
import run_match  # noqa: E402
from colossus import ColossusMissing  # noqa: E402
from run_match import play_game, score_stats, sprt  # noqa: E402
from exact import ask  # noqa: E402
from test_shadow import BUILD, CORE, POSITIONS, altered, make, symbols  # noqa: E402

JIFFY, IRQ = 16421, 219     # an interrupt comes every so many cycles and takes so many
SHUFFLE = "g1f3 g8f6 f3g1 f6g8".split()


class Fake(engines.Engine):
    """Plays a script; `script` is shared by both sides, indexed by ply."""

    def __init__(self, script):
        self.script = script

    def new_game(self, opening, fen=None):
        self.board = chess.Board(fen) if fen else chess.Board()
        for u in opening:
            self.board.push_uci(u)
        self.start = len(self.board.move_stack)

    def go(self):
        item = self.script[len(self.board.move_stack) - self.start]
        if isinstance(item, Exception):
            raise item
        move = chess.Move.from_uci(item)
        if move in self.board.legal_moves:
            self.board.push(move)
        return move, 10

    def push(self, uci, cost=0):
        self.board.push_uci(uci)


class Random(Fake):
    """First legal move that does not capture or push a pawn."""

    def __init__(self):
        super().__init__(None)

    def go(self):
        moves = sorted(self.board.legal_moves, key=chess.Move.uci)
        move = next((m for m in moves if not self.board.is_zeroing(m)), moves[0])
        self.board.push(move)
        return move, 10


def play(script, opening=(), fen=None):
    return play_game(Fake(script), Fake(script), list(opening), fen=fen)


# White wins a rook on the first move; the kings then walk without repeating.
ROOK_UP = "4k3/8/8/8/8/8/r7/R3K3 w - - 0 1"
WALK = "a1a2 e8d8 e1e2 d8c8 e2e3 c8b8 e3e4 b8c7 e4d4 c7d6 d4c4".split()


def test_material_adjudication_needs_ten_half_moves():  # +500cp for 9 half-moves: play on; for 10: win
    # asked for a tenth move after 9 half-moves: the script's crash shows that
    game = play(WALK[:9] + [RuntimeError("still playing")], fen=ROOK_UP)
    assert game["reason"].startswith("crash") and game["plies"] == 9
    game = play(WALK[:10], fen=ROOK_UP)
    assert (game["result"], game["reason"], game["plies"]) == ("1-0", "material", 10)


def test_without_the_material_rule_a_game_goes_on_to_its_end():
    script = WALK[:10] + [RuntimeError("still playing")]
    game = play_game(Fake(script), Fake(script), [], ROOK_UP, by_material=False)
    assert game["reason"].startswith("crash") and game["plies"] == 10
    game = play_game(Fake(["a1a8"]), Fake([]), [], "6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1", by_material=False)
    assert (game["result"], game["reason"]) == ("1-0", "checkmate")


@pytest.mark.parametrize("workers", [1, 2])
def test_a_match_without_the_material_rule(tmp_path, workers):
    lines = ["e2e4 e7e5 d1g4 d7d6 g4c8 d8c8".split()]      # a queen for a bishop
    for rule, ends in ((True, {"material": 2}), (False, {"threefold": 2})):
        r = run_match.run_match("random", "random", lines, 0, 1, workers=workers, make=make_fake,
                                out=tmp_path / str(rule), by_material=rule)
        assert r["end_reasons"] == ends and r["material_rule"] is rule


def test_300_half_moves_is_a_draw(monkeypatch):
    for name in ("is_repetition", "is_fifty_moves", "is_fivefold_repetition",
                 "is_seventyfive_moves"):
        monkeypatch.setattr(chess.Board, name, lambda *a: False)
    game = play_game(Random(), Random(), [])
    assert (game["result"], game["reason"], game["plies"]) == ("1/2-1/2", "300 half-moves", 300)
    short = Random()
    short.max_plies = 254           # a program that ends its games there
    for sides in ((Random(), short), (short, Random())):
        game = play_game(*sides, [])
        assert (game["result"], game["reason"], game["plies"]) == ("1/2-1/2", "254 half-moves", 254)


def test_threefold_and_fifty_move_draws():
    # the start position occurs for the third time after 8 half-moves, no earlier
    game = play(SHUFFLE * 2)
    assert (game["result"], game["reason"], game["plies"]) == ("1/2-1/2", "threefold", 8)
    game = play(["e1e2"], fen="4k3/8/8/8/8/8/8/R3K3 w - - 99 80")
    assert (game["result"], game["reason"]) == ("1/2-1/2", "fifty moves")
    game = play([], opening=SHUFFLE * 2)  # over before anyone is asked
    assert game["plies"] == 8


def test_checkmate_beats_fifty_moves():
    game = play(["a1a8"], fen="6k1/5ppp/8/8/8/8/8/R3K3 w - - 99 80")
    assert (game["result"], game["reason"]) == ("1-0", "checkmate")


def test_illegal_move_by_our_engine_is_a_loss():
    assert play(["e2e5"])["result"] == "0-1"
    assert play(["e2e4", "e2e4"])["result"] == "1-0"
    crash = play([RuntimeError("boom")])
    assert crash["result"] == "0-1" and "boom" in crash["reason"]


class Stalls(Random):
    """An opponent like Colossus: cannot read its move on some openings."""

    void_errors = (engines.ColossusStall,)

    def __init__(self, bad):
        super().__init__()
        self.bad = bad

    def new_game(self, opening):
        super().new_game(opening)
        self.opening, self.games = opening, getattr(self, "games", 0) + 1

    def go(self):
        # stall only as White, so the first game of the pair completes
        if self.opening in self.bad and self.board.turn == chess.WHITE:
            raise engines.ColossusStall("unreadable")
        return super().go()


OPENINGS = [[m.uci(), r] for m in chess.Board().legal_moves
            for r in ("e7e5", "d7d5")]  # 40 distinct lines


def fake_match(tmp_path, bad, count):
    made = {"a": Random(), "b": Stalls(bad)}
    return run_match.run_match("a", "b", OPENINGS, 0, count, workers=1,
                               out=tmp_path, make=made.__getitem__)


def test_stall_replaces_opening_for_both_colours(tmp_path):
    result = fake_match(tmp_path, [OPENINGS[1]], 20)
    assert [r["opening"] for r in result["replaced"]] == [1]
    assert not result["void"]
    assert result["w"] + result["d"] + result["l"] == 40
    assert result["openings_used"] == [0, *range(2, 21)]
    pgn = (tmp_path / "games.pgn").read_text()
    assert pgn.count("[Event ") == 40 and '[Round "1.' not in pgn
    assert json.loads((tmp_path / "result.json").read_text()) == result


def test_over_five_percent_replacements_voids_run(tmp_path):
    assert not fake_match(tmp_path / "1", OPENINGS[:1], 20)["void"]   # exactly 5%
    result = fake_match(tmp_path / "2", OPENINGS[:2], 20)
    assert result["void"] and len(result["replaced"]) == 2


def test_score_stats():
    s = score_stats(100, 0, 100)
    assert s["score"] == .5 and .42 < s["lo95"] < .44 and .56 < s["hi95"] < .58
    assert s["elo"] == 0
    assert score_stats(3, 0, 0)["elo"] is None


def test_sprt():
    assert sprt(10, 10, 10, 0, 10) == "continue"
    assert sprt(700, 200, 100, 0, 10) == "accept"
    assert sprt(100, 200, 700, 0, 10) == "reject"
    assert sprt(1, 0, 0, 0, 10) == "continue"   # all wins: no variance, no crash
    assert sprt(50, 0, 0, 0, 10) == "accept"


def test_parallel_run_matches_serial(tmp_path):
    args = ("old:50", "old:50", [["e2e4", "e7e5"], ["d2d4", "d7d5"]], 0, 2)
    one = run_match.run_match(*args, workers=1, out=tmp_path / "1")
    two = run_match.run_match(*args, workers=2, out=tmp_path / "2")
    assert [one[k] for k in "wdl"] == [two[k] for k in "wdl"]
    assert one["w"] + one["d"] + one["l"] == 4 and one["l"] == one["w"]


def test_old_engines_play_and_report_nodes():
    for spec in ("old:400", "oldfull:2"):
        e = engines.make_engine(spec)
        e.new_game(["e2e4", "e7e5", "g1f3", "b8c6"])   # in the old book
        move, cost = e.go()
        assert e.board.peek() == move
        assert cost > 100 and (spec != "old:400" or cost <= 400)  # searched, on budget
        e.close()


def test_colossus_against_old_in_both_colours():
    ours, col = engines.make_engine("old:200"), engines.make_engine("colossus")
    for white, black in ((ours, col), (col, ours)):
        for e in (white, black):
            e.new_game(["e2e4", "e7e5"])
        for turn in range(4):
            mover, other = (white, black) if turn % 2 == 0 else (black, white)
            move, cost = mover.go()
            other.push(move.uci())
            assert cost > 0
        assert ours.board.fen() == col.board.fen()
    ours.close(), col.close()


def test_colossus_without_its_files_stops_the_match_before_play(tmp_path, monkeypatch):
    def missing(keys=False):
        raise ColossusMissing("ready.ram.bin")
    monkeypatch.setattr(engines, "require_files", missing)
    assert not issubclass(ColossusMissing, engines.ColossusEngine.void_errors)
    with pytest.raises(ColossusMissing, match="ready.ram.bin"):
        run_match.run_match("old:1", "colossus", OPENINGS, 0, 2, workers=1, out=tmp_path)
    assert not list(tmp_path.iterdir())


def test_colossus_long_pokes_the_time_control(monkeypatch):
    seen = {}
    monkeypatch.setattr(engines, "require_files", lambda *_: None)
    monkeypatch.setattr(engines, "ColossusGame",
                        lambda opening, pokes, **_: seen.setdefault("pokes", dict(pokes)))
    engines.make_engine("colossus:long").new_game([])
    assert seen["pokes"] == {0xB468: 0, 0xB469: 45, 0xB46A: 0, 0xB46B: 0, 0xB46C: 45, 0xB46D: 0,
                             0xB46E: 45, 0xB46F: 0}


def test_colossus_at_its_strongest(monkeypatch):
    seen = []
    monkeypatch.setattr(engines, "require_files", lambda *_: None)
    monkeypatch.setattr(engines, "ColossusGame", lambda opening, **k: seen.append(k))
    for spec in ("colossus:strongest", "colossus:strongest-unpredicting"):
        engine = engines.make_engine(spec)
        engine.new_game([])
        assert engine.predicts == (spec == "colossus:strongest")
        pokes = dict(seen[-1].pop("pokes"))
        assert seen.pop() == {"keys": True, "seconds": 180}
        assert pokes.pop(0xB49B) == engine.predicts
        # what the menu writes for 0 seconds, 3 minutes..., see test_colossus.py
        assert pokes == {0xB407: 1, 0xB468: 0, 0xB469: 0, 0xB46A: 3, 0xB46B: 0, 0xB46C: 0, 0xB46D: 3,
                         0xB46E: 0, 0xB46F: 3}
    with pytest.raises(ValueError):
        engines.make_engine("colossus:stronger")


def test_the_opponent_is_told_how_long_the_move_took():
    """Colossus thinks for as long; without that number its prediction is nothing."""
    class Told(Fake):
        def push(self, uci, cost=0):
            super().push(uci)
            told.append((uci, cost))
    told = []
    play_game(Told(WALK), Told(WALK), [], fen=ROOK_UP)
    assert told[:2] == [("a1a2", 10), ("e8d8", 10)]


def test_prediction_needs_an_opponent_that_counts_cycles(tmp_path):
    made = {"a": Random(), "b": Random()}
    made["b"].predicts = True
    with pytest.raises(ValueError, match="cycles"):
        run_match.run_match("a", "b", OPENINGS, 0, 1, workers=1, out=tmp_path, make=made.__getitem__)
    assert not list(tmp_path.iterdir())


def test_the_wall_clock_grows_with_the_limit(monkeypatch):
    seen = []

    class Timer:
        def __init__(self, seconds, kill):
            seen.append(seconds)

        def start(self):
            raise InterruptedError

    monkeypatch.setattr(engines.threading, "Timer", Timer)
    monkeypatch.setattr(engines.os, "access", lambda *_: True)
    for cycles in (14_000_000, 180_000_000):
        engine = engines.AsmEngine("x/core", cycles)
        engine.proc = SimpleNamespace(kill=None)
        engine._position = lambda: None
        engine._send = lambda line: None
        with pytest.raises(InterruptedError):
            engine._search()
    assert seen == [engines.MOVE_TIMEOUT, 1800]


# ---- the 6502 core at equal time ----

IMAGE = CORE / "build/6502/core"
LINE = "e2e4 e7e5 g1f3 b8c6 f1b5 a7a6"


@pytest.fixture(scope="module")
def core():
    made = make("core-image", "build/6502/core_sim")
    assert made.returncode == 0, made.stdout + made.stderr
    return [BUILD / "core_sim", IMAGE]


def numbers(answer):
    """An answer to go as {word: number}, without the move."""
    words = answer.split()
    return {k: int(v) for k, v in zip(words[2::2], words[3::2])}


def test_the_cycles_of_a_move_are_all_of_them(core):
    """Both moves since the last search, the search from JSR to RTS, and the interrupts."""
    before, after = (f"position startpos moves {line}" for line in (LINE, LINE + " b5a4 g8f6"))
    middle = f"position startpos moves {LINE} b5a4"
    go = "go cycles 14000000 nodes 300"
    alone, plain, both, again = map(numbers, ask(core, [
        "new", after, go, "new", after, "go nodes 300", "new", before, middle, after, go, go]))
    assert alone["making"] == 0                         # an opening is set up, not played
    assert 40_000 < both["making"] < 60_000 and again["making"] == 0
    moves = sum(numbers(a)["making"] for a in ask(core, [
        "new", before, middle, go, "new", middle, after, go]))
    assert both["making"] == moves                      # one and one
    for a in (alone, both):
        search = a["cycles"] - a["making"] - a["interrupts"] * IRQ
        assert search == plain["cycles"] and a["nodes"] == 300
        assert a["interrupts"] == (a["cycles"] - 6) // JIFFY + 1    # the first at once, none within the RTS


def test_no_move_takes_longer_than_the_limit(core):
    """The last search of 20 games. A match looks at every move: more than the limit is a crash."""
    limit, lines = 14_000_000, [line.split() for line in POSITIONS[5::len(POSITIONS) // 20][:20]]

    def run(part):
        return ask(core, [text for line in part for text in (
            "new", f"position {' '.join(line[:-2])}", f"position {' '.join(line)}", f"go cycles {limit}")])
    with ThreadPoolExecutor(5) as pool:
        answers = [numbers(a) for part in pool.map(run, (lines[i::5] for i in range(5))) for a in part]
    assert len(answers) == 20
    for a in answers:
        assert limit - 100_000 <= a["cycles"] <= limit and a["making"] > 20_000, a
        assert a["cycles"] - a["after"] - (limit - 100_000) < 300, a    # the order comes on time


def test_uneven_time_is_never_over_twice_the_usual(core):
    """And used: less where nothing changes, more in trouble. The node limit still holds."""
    usual = 3_000_000
    lines = [text for line in POSITIONS[4::len(POSITIONS) // 40][:40] for text in (
        "new", f"position {line.rsplit(' ', 2)[0]}", f"position {line}", f"go uneven {usual}")]
    parts = [lines[i::4] for i in range(4)]
    lines = [[text for four in list(zip(*parts))[i::5] for text in four] for i in range(5)]
    with ThreadPoolExecutor(5) as pool:
        answers = [numbers(a) for part in pool.map(lambda some: ask(core, some), lines) for a in part]
    assert len(answers) == 40 and all(a["making"] > 20_000 for a in answers)
    cycles = [a["cycles"] for a in answers]
    assert max(cycles) <= 2 * usual and min(cycles) >= usual / 2 - 120_000
    assert sum(c < .9 * usual for c in cycles) >= 5 and sum(c > 1.1 * usual for c in cycles) >= 5
    assert numbers(ask(core, ["new", "position startpos", f"go uneven {usual} nodes 20"])[0])["nodes"] == 20


def test_the_spec_for_uneven_time(monkeypatch):
    monkeypatch.setattr(engines.os, "access", lambda *_: True)
    engine = engines.make_engine("asm:x/core:14000000:uneven:0.9")
    assert engine.limit == "uneven 12600000" and engine.command[1] == "x/core"
    assert engines.make_engine("asm:x/core:14000000").limit == "cycles 14000000"
    for wrong in ("asm:x/core:14000000:uneven:0", "asm:x/core:14000000:uneven:"):
        with pytest.raises(ValueError):
            engines.make_engine(wrong)


def asm_game(limit, opening):
    engine, other = engines.make_engine(f"asm:{IMAGE}:{limit}"), Random()
    try:
        return [play_game(*pair, opening) for pair in ((engine, other), (other, engine), (engine, other))]
    finally:
        engine.close()


def test_the_same_game_takes_the_same_cycles(core):
    first, black, again = asm_game(400_000, LINE.split())
    assert first["board"] == again["board"] and first["white_costs"] == again["white_costs"]
    assert "forfeit" not in first and max(first["white_costs"] + black["black_costs"]) <= 400_000
    assert first["white_answers"] == again["white_answers"] and not first["black_answers"]
    assert [numbers(a)["cycles"] for a in first["white_answers"]] == first["white_costs"]
    # and they are the model's moves: core_sim has it search as far and compares all it leaves
    lines, moves = ["new", f"position startpos moves {LINE}"], [m.uci() for m in first["board"].move_stack]
    for n in range(len(LINE.split()), len(moves), 2):
        lines += [f"position startpos moves {' '.join(moves[:n])}", "go cycles 400000"]
    assert ask([*core, "--beside"], lines) == first["white_answers"]


def test_a_move_over_the_limit_is_a_crash(core):
    game, *_ = asm_game(20_000, LINE.split())           # less than a search takes before its first move
    assert game["result"] == "0-1" and game["forfeit"] == "crash"
    result = subprocess.run(core, input="new\nposition startpos\ngo cycles 20000\n", capture_output=True, text=True)
    assert result.returncode == 1 and "over the limit of 20000" in result.stderr and not result.stdout


def test_a_core_that_plays_otherwise_is_noticed_beside_the_model(core, tmp_path):
    copy = altered(IMAGE, tmp_path, symbols(IMAGE)["MARGIN_LOW"], 4)
    lines = [text for position in POSITIONS[:8] for text in ("new", f"position {position}", "go cycles 5000000")]
    run = [subprocess.run([core[0], image, "--beside"], input="\n".join(lines) + "\n", capture_output=True, text=True)
           for image in (IMAGE, copy)]
    assert run[0].returncode == 0 and "8 searches agree" in run[0].stderr
    assert run[1].returncode == 1 and "the core differs from the model" in run[1].stderr


class Costly(Random):
    unit = "cycles"

    def __init__(self, cost):
        super().__init__()
        self.cost = cost

    def go(self):
        return super().go()[0], self.cost


def test_every_cost_of_both_sides_is_kept(tmp_path):
    result = run_match.run_match("a", "b", OPENINGS, 0, 1, workers=1, out=tmp_path,
                                 make={"a": Costly(11), "b": Costly(10)}.__getitem__)
    kept = json.loads((tmp_path / "result.json").read_text())["games"]
    for side, cost, a in (("a_cost", 11, True), ("b_cost", 10, False)):
        costs = [c for g in kept for c in g["white_costs" if g["a_white"] == a else "black_costs"]]
        assert set(costs) == {cost} and sum(costs) == result[side]["total"] and len(costs) == result[side]["moves"]


def test_what_counts_the_cycles_is_hashed_with_the_image(core, tmp_path):
    result = run_match.run_match(f"asm:{IMAGE}:1000000", "old:1", OPENINGS, 0, 1, workers=1, out=tmp_path)
    assert result["a_sha256"] == hashlib.sha256((BUILD / "core.bin").read_bytes()).hexdigest()
    assert result["a_runner_sha256"] == hashlib.sha256((BUILD / "core_sim").read_bytes()).hexdigest()
    assert result["b_sha256"] and result["b_runner_sha256"] is None


def test_the_simulator_of_colossus_is_hashed(tmp_path):
    """It counts Colossus's half of the time rule. Colossus itself is not one file."""
    colossus, made = engines.make_engine("colossus"), {"a": Random(), "b": Random()}
    made["b"].binary, made["b"].runner = colossus.binary, colossus.runner
    result = run_match.run_match("a", "b", OPENINGS, 0, 1, workers=1, out=tmp_path, make=made.__getitem__)
    simulator = CORE.parent / "tools/fastcolossus/fastcolossus"
    assert result["b_sha256"] is None
    assert result["b_runner_sha256"] == hashlib.sha256(simulator.read_bytes()).hexdigest()


@pytest.mark.parametrize("a, b, equal", [(Costly(11), Costly(10), False), (Costly(10), Costly(10), True),
                                         (Costly(11), Random(), None)])
def test_more_cycles_than_the_opponent_is_not_equal_time(tmp_path, a, b, equal):
    result = run_match.run_match("a", "b", OPENINGS, 0, 1, workers=1, out=tmp_path, make={"a": a, "b": b}.__getitem__)
    assert result["equal_time"] is equal
    assert ("NOT AT EQUAL TIME" in run_match.summary(result)) == (equal is False)


def test_model_engine_speaks_the_protocol(tmp_path):
    log = tmp_path / "log"
    fake = tmp_path / "model"
    fake.write_text(f"""#!{sys.executable}
import sys
for line in sys.stdin:
    open({str(log)!r}, "a").write(line)
    if line.startswith("go"):
        print("move e7e5 score -3 nodes 77 depth 4", flush=True)
    if line == "quit\\n":
        break
""")
    fake.chmod(0o755)
    e = engines.make_engine(f"model:{fake}:500:tt=1,depth=4")
    for _ in range(2):
        e.new_game([])
        e.push("e2e4")
        assert e.go() == (chess.Move.from_uci("e7e5"), 77)
    e.close()
    once = ["new", "position startpos moves e2e4", "go nodes 500 depth 4"]
    assert log.read_text().splitlines() == ["option tt 1", *once, *once, "quit"]


def test_dead_model_is_a_loss_and_restarts(tmp_path):
    fake = tmp_path / "model"
    fake.write_text("#!/bin/sh\nread x\nexit 1\n")
    fake.chmod(0o755)
    e = engines.make_engine(f"model:{fake}:1")
    for _ in range(2):
        assert play_game(e, Random(), [])["result"] == "0-1"
    e.close()


def test_a_model_with_a_broken_pipe_is_closed(monkeypatch):
    """What is left in the buffer of a dead process breaks at one moment or another: it is dead all the same."""
    e = engines.make_engine("model:/bin/sh:1")
    e.proc = proc = subprocess.Popen(["/bin/sh", "-c", "exit 1"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def broken(*args, **more):
        raise BrokenPipeError
    monkeypatch.setattr(proc, "communicate", broken)
    e.close()
    assert e.proc is None and proc.returncode is not None


def test_unknown_spec():
    with pytest.raises(ValueError):
        engines.make_engine("stockfish")


def fake_stockfish(tmp_path, monkeypatch):
    """Plays g1f3 at once; what it was told is in the file returned."""
    fake, log = tmp_path / "fake", tmp_path / "log"
    fake.write_text(f"""#!/bin/sh
echo 'Stockfish X by them'
while read -r line; do
    echo "$line" >> {log}
    case $line in
        uci) echo uciok;; isready) echo readyok;; quit) exit;;
        go*) echo 'info depth 9 seldepth 9 nodes 800 pv g1f3'
             echo 'info depth 10 currmove g1f3 currmovenumber 1'; echo 'bestmove g1f3 ponder g8f6';;
    esac
done
""")
    fake.chmod(0o755)
    monkeypatch.setattr(engines, "STOCKFISH", str(fake))
    return log


def test_stockfish_at_a_whole_level(tmp_path, monkeypatch):
    log = fake_stockfish(tmp_path, monkeypatch)
    e = engines.make_engine("stockfish:skill3")
    e.new_game([])
    e.go()
    e.close()
    assert e.settings == ("Stockfish X, Threads 1, Hash 16, UCI_LimitStrength false, Skill Level 3, "
                          "no book, 120 s + 1 s a game")
    assert log.read_text().splitlines() == [
        "uci", "setoption name Threads value 1", "setoption name Hash value 16",
        "setoption name UCI_LimitStrength value false", "setoption name Skill Level value 3", "ucinewgame",
        "isready", "position startpos", "go wtime 120000 btime 120000 winc 1000 binc 1000", "quit"]
    e = engines.make_engine("stockfish:skill0:12+0.1")
    assert (e.options["Skill Level"], e.seconds, e.increment) == ("0", 12, .1)


def test_stockfish_is_set_and_timed_as_its_spec_says(tmp_path, monkeypatch):
    """Without a Stockfish: what it is told, and that only its own thinking runs down its clock."""
    log, ticks = fake_stockfish(tmp_path, monkeypatch), iter(range(0, 10**6, 5))
    monkeypatch.setattr(engines.time, "perf_counter", lambda: next(ticks) / 2)     # 2.5 s a look
    e = engines.make_engine("stockfish:2000")
    e.new_game(["e2e4", "e7e5"])
    assert e.go() == (chess.Move.from_uci("g1f3"), 2500) and e.unit == "ms"
    for _ in range(9):
        next(ticks)             # ours
    e.push("b8c6")
    e.fen, e.board = None, chess.Board()        # where g1f3 is legal again
    e.go()
    assert e.answers == ["move g1f3 ms 2500 depth 9 nodes 800"] * 2
    assert e.settings == ("Stockfish X, Threads 1, Hash 16, UCI_LimitStrength true, UCI_Elo 2000, "
                          "no book, 120 s + 1 s a game")
    e.new_game([])              # the same process, another game: its hash is cleared and its clock full
    e.go()
    e.close()
    start = ["ucinewgame", "isready"]
    assert log.read_text().splitlines() == [
        "uci", "setoption name Threads value 1", "setoption name Hash value 16",
        "setoption name UCI_LimitStrength value true", "setoption name UCI_Elo value 2000", *start,
        "position startpos moves e2e4 e7e5", "go wtime 120000 btime 120000 winc 1000 binc 1000",
        "position startpos", "go wtime 118500 btime 118500 winc 1000 binc 1000", *start,
        "position startpos", "go wtime 120000 btime 120000 winc 1000 binc 1000", "quit"]
    e = engines.make_engine("stockfish:1320:2+0.1")
    e.new_game([])              # late on a busy machine: logged, no loss, and it goes on with its increment
    e.go()
    e.board = chess.Board()
    e.go()
    e.close()
    assert e.answers == ["move g1f3 ms 2500 depth 9 nodes 800 late 500", "move g1f3 ms 2500 depth 9 nodes 800 late 2400"]
    went = [line for line in log.read_text().splitlines() if line.startswith("go")][-2:]
    assert went == ["go wtime 2000 btime 2000 winc 100 binc 100", "go wtime 100 btime 100 winc 100 binc 100"]


def test_a_stockfish_that_says_nothing_is_not_waited_for(tmp_path, monkeypatch):
    fake = tmp_path / "fake"
    fake.write_text("#!/bin/sh\nexec sleep 5\n")
    fake.chmod(0o755)
    monkeypatch.setattr(engines, "STOCKFISH", str(fake))
    e = engines.make_engine("stockfish:2000")
    e.timeout, started = .1, time.monotonic()
    with pytest.raises(RuntimeError, match="no Stockfish from"):
        e.new_game([])
    e.close()
    assert time.monotonic() - started < 2


@pytest.mark.parametrize("spec", ["stockfish:1319", "stockfish:3191", "stockfish:", "stockfish:2000:10",
                                  "stockfish:2000:0+1", "stockfish:skill", "stockfish:skill20",
                                  "stockfish:skill-1", "stockfish:skill3.5"])
def test_stockfish_refuses_what_it_cannot_play(spec):
    with pytest.raises(ValueError):
        engines.make_engine(spec)


def test_a_missing_stockfish_stops_a_match_before_play(tmp_path, monkeypatch):
    monkeypatch.setattr(engines, "STOCKFISH", "/no/such/engine")
    with pytest.raises(ValueError, match="/no/such/engine"):
        run_match.run_match("old:1", "stockfish:2000", OPENINGS, 0, 1, workers=1, out=tmp_path)
    assert not list(tmp_path.iterdir())


@pytest.mark.skipif(not Path(engines.STOCKFISH).is_file(), reason=f"no Stockfish at {engines.STOCKFISH}")
def test_stockfish_plays_and_its_games_tell_its_settings(tmp_path):
    make = {"a": lambda: engines.make_engine("stockfish:1320:0.2+0.001"), "b": Random}
    result = run_match.run_match("a", "b", OPENINGS, 0, 1, workers=1, out=tmp_path, make=lambda s: make[s]())
    assert not any(result["forfeits"]["a"].values()) and result["a_cost"]["moves"] > 4
    assert result["a_cost"]["max"] < 2000
    assert result["a_sha256"] == hashlib.sha256(Path(engines.STOCKFISH).read_bytes()).hexdigest()
    pgn = (tmp_path / "games.pgn").read_text()
    assert pgn.count("Settings \"Stockfish ") == 2 and "UCI_Elo 1320" in pgn


def test_missing_model_binary_is_an_error_not_a_run_of_losses():
    with pytest.raises(ValueError):
        engines.make_engine("model:/no/such/binary:100")


class Crashes(Random):
    def go(self):
        raise RuntimeError("down")


class Hunter(Random):
    """Mates if it can, else takes or promotes the most, else pushes a pawn:
    beats the shuffling Random on the board, from either side."""

    def go(self):
        def worth(move):
            self.board.push(move)
            mate, balance = self.board.is_checkmate(), run_match.material(self.board)
            self.board.pop()
            mine = balance if self.board.turn == chess.WHITE else -balance
            return mate, mine, self.board.is_zeroing(move), move.uci()
        move = max(self.board.legal_moves, key=worth)
        self.board.push(move)
        return move, 10


def sprt_match(tmp_path, b, count=40):
    made = {"a": Hunter(), "b": b}
    return run_match.run_match("a", "b", OPENINGS, 0, count, workers=1, out=tmp_path,
                               sprt_bounds=(0, 10), make=made.__getitem__)


def test_sprt_stops_the_run_early(tmp_path):
    result = sprt_match(tmp_path, Random())
    assert result["sprt"] == "accept" and result["l"] == 0 and not result["void"]
    assert len(result["openings_used"]) < 20
    assert sum(result["end_reasons"].values()) == result["w"] + result["d"]
    assert result["forfeits"] == {s: {"illegal": 0, "crash": 0} for s in "ab"}


def test_replacements_are_judged_against_openings_played(tmp_path):
    # 1 of 40 planned is within 5%; 1 of the few an early SPRT stop scores is not
    result = sprt_match(tmp_path, Stalls(OPENINGS[:1]))
    assert len(result["replaced"]) == 1 and len(result["openings_used"]) < 20
    assert result["void"] and result["sprt"] == "invalid"


class Illegal(Random):
    def go(self):
        return chess.Move.from_uci("e1e5"), 10


@pytest.mark.parametrize("b, kind", [(Crashes, "crash"), (Illegal, "illegal")])
def test_a_forfeit_makes_the_run_invalid(tmp_path, b, kind):
    result = sprt_match(tmp_path, b(), count=20)
    games = result["w"] + result["d"] + result["l"]
    assert games == result["w"] > 0                      # still scored as losses
    assert result["sprt"] == "invalid"
    assert result["forfeits"]["b"][kind] == games == result["end_reasons"][kind]
    assert result["forfeits"]["a"] == {"illegal": 0, "crash": 0}
    text = run_match.summary(result)
    assert "INVALID" in text and f'"{kind}": {games}' in text


def test_forfeit_in_a_replaced_opening_still_counts(tmp_path):
    class Voids(engines.ColossusStall):
        pass

    class Opponent(Random):
        """Voids the pair's second game; our side crashed in the first."""
        void_errors = (Voids,)

        def go(self):
            if self.board.turn == chess.WHITE and self.opening == OPENINGS[0]:
                raise Voids("unreadable")
            return super().go()

        def new_game(self, opening, fen=None):
            super().new_game(opening, fen)
            self.opening = opening

    class CrashOnce(Random):
        def go(self):
            if self.board.move_stack[1].uci() == "e7e5" and self.board.turn == chess.WHITE \
                    and self.board.move_stack[0].uci() == OPENINGS[0][0]:
                raise RuntimeError("down")
            return super().go()

    made = {"a": CrashOnce(), "b": Opponent()}
    result = run_match.run_match("a", "b", OPENINGS, 0, 20, workers=1, out=tmp_path,
                                 make=made.__getitem__)
    assert [r["opening"] for r in result["replaced"]] == [0]
    assert result["forfeits"]["a"]["crash"] == 1 and "crash" not in result["end_reasons"]
    assert "INVALID" in run_match.summary(result)


class SlowStart(Hunter):
    """Slow in the first opening, so later pairs finish before it."""

    def new_game(self, opening, fen=None):
        super().new_game(opening, fen)
        if opening == OPENINGS[0]:
            time.sleep(1)


class Broken(Stalls):
    """Fails in a way no rule covers on one opening."""

    def go(self):
        if self.opening == OPENINGS[3]:
            raise ValueError("a bug")
        return super().go()


def make_fake(spec):    # by name, for worker processes
    return {"slow": SlowStart, "hunter": Hunter, "random": Random, "broken": lambda: Broken([]),
            "stalls": lambda: Stalls([OPENINGS[2], OPENINGS[5]]),
            "late": lambda: Stalls(OPENINGS[18:24])}[spec]()


def decided(tmp_path, b, workers, a=None, **kwargs):
    # With one worker no pair can overtake another: there the wait would test nothing.
    a = a or ("slow" if workers > 1 else "hunter")
    r = run_match.run_match(a, b, OPENINGS, 0, workers=workers, make=make_fake,
                            out=tmp_path / str(workers), **kwargs)
    return r, {k: r[k] for k in ("w", "d", "l", "sprt", "void", "openings_used", "replaced",
                                 "games", "a_cost", "end_reasons")}


def test_sprt_is_decided_in_opening_order(tmp_path):
    options = {"count": 38, "sprt_bounds": (0, 10)}
    alone, want = decided(tmp_path, "random", 1, **options)
    result, got = decided(tmp_path, "random", 4, **options)
    assert got == want and got["sprt"] == "accept"
    scored = got["openings_used"]
    assert scored == list(range(len(scored))) and len(scored) < 38
    assert got["w"] + got["d"] + got["l"] == 2 * len(scored) == len(got["games"])
    # what else finished is kept, apart from the score
    beyond = [g["opening"] for g in result["beyond"]["games"]]
    assert beyond and min(beyond) >= len(scored)
    assert alone["beyond"] == {"games": [], "replaced": []}
    pgn = (tmp_path / "4" / "games.pgn").read_text()
    assert pgn.count("[Event ") == len(got["games"]) + len(beyond)
    assert '"beyond": ' in run_match.summary(result)


def test_stalls_past_the_deciding_pair_do_not_void_the_run(tmp_path):
    result, _ = decided(tmp_path, "late", 4, count=38, sprt_bounds=(0, 10))
    assert len(result["beyond"]["replaced"]) >= 2       # over 5% of 38
    assert result["sprt"] == "accept" and not result["void"] and not result["replaced"]


def test_substitutes_are_the_next_openings_in_order(tmp_path, monkeypatch):
    monkeypatch.setattr(run_match, "MAX_REPLACED", 1)
    _, want = decided(tmp_path, "stalls", 1, count=20)
    _, got = decided(tmp_path, "stalls", 4, count=20)
    assert got == want
    assert [r["opening"] for r in got["replaced"]] == [2, 5]
    assert got["openings_used"] == [0, 1, 3, 4, *range(6, 22)]


@pytest.mark.parametrize("left", ["games.pgn", "result.json"])
def test_existing_results_are_not_overwritten(tmp_path, left):
    (tmp_path / left).write_text("evidence")
    with pytest.raises(FileExistsError, match=left):
        fake_match(tmp_path, [], 1)
    assert [f.name for f in tmp_path.iterdir()] == [left]
    assert (tmp_path / left).read_text() == "evidence"


@pytest.mark.parametrize("workers", [1, 4])
def test_an_unexpected_error_keeps_the_results_so_far(tmp_path, workers):
    with pytest.raises(ValueError, match="a bug"):
        decided(tmp_path, "broken", workers, count=20)
    result = json.loads((tmp_path / str(workers) / "result.json").read_text())
    assert result["void"] and "ValueError: a bug" in result["void_reason"]
    assert result["openings_used"] == [0, 1, 2]
    assert result["w"] + result["d"] + result["l"] == 6 == len(result["games"])
    pgn = (tmp_path / str(workers) / "games.pgn").read_text()
    assert pgn.count("[Event ") == 6 + len(result["beyond"]["games"])


def test_the_result_tells_what_was_played(tmp_path):
    lines = tmp_path / "lines.txt"
    lines.write_text("e2e4 e7e5\n")
    binary = tmp_path / "engine"
    binary.write_bytes(b"as checked")

    class Rebuilt(Random):              # the file changes during the match
        def new_game(self, *args):
            binary.write_bytes(b"later")
            super().new_game(*args)

    made = {"a": Rebuilt(), "b": Random()}
    made["a"].binary = binary
    result = run_match.run_match("a", "b", [["e2e4", "e7e5"]], 0, 1, workers=1,
                                 out=tmp_path / "out", make=made.__getitem__,
                                 openings_file=lines)
    assert result["openings_file"] == str(lines)
    assert result["openings_sha256"] == hashlib.sha256(lines.read_bytes()).hexdigest()
    assert result["a_sha256"] == hashlib.sha256(b"as checked").hexdigest()
    assert result["b_sha256"] is None               # not a file
    assert result["material_rule"] is True          # unless told otherwise
    assert json.loads((tmp_path / "out" / "result.json").read_text()) == result


def test_an_interrupt_keeps_the_results_so_far(tmp_path, monkeypatch):
    calls = []

    def interrupted(*args, **kwargs):
        calls.append(1)
        if len(calls) == 3:
            raise KeyboardInterrupt
        return wait(*args, **kwargs)

    wait = run_match.wait
    monkeypatch.setattr(run_match, "wait", interrupted)
    with pytest.raises(KeyboardInterrupt):
        fake_match(tmp_path, [], 20)
    result = json.loads((tmp_path / "result.json").read_text())
    assert "KeyboardInterrupt" in result["void_reason"]
    assert result["openings_used"] == [0, 1, 2]     # the running pair was let finish


# ---- failures of the runner itself: the results so far survive them ----

class BrokenPipe:
    """Standard error whose reader has gone away after two lines."""

    def __init__(self):
        self.lines = 0

    def write(self, text):
        self.lines += text.count("\n")
        if self.lines > 2:
            raise BrokenPipeError("reader gone")
        return len(text)

    def flush(self):
        pass


@pytest.mark.parametrize("workers", [1, 4])
def test_lost_progress_output_does_not_stop_the_match(tmp_path, monkeypatch, workers):
    monkeypatch.setattr(sys, "stderr", BrokenPipe())
    result, _ = decided(tmp_path, "random", workers, a="hunter", count=8)
    assert not result["void"] and result["openings_used"] == list(range(8))
    assert json.loads((tmp_path / str(workers) / "result.json").read_text()) == result


@pytest.mark.parametrize("workers", [1, 4])
def test_lost_progress_output_does_not_hide_an_error(tmp_path, monkeypatch, workers):
    monkeypatch.setattr(sys, "stderr", BrokenPipe())
    with pytest.raises(ValueError, match="a bug"):
        decided(tmp_path, "broken", workers, a="hunter", count=20)
    result = json.loads((tmp_path / str(workers) / "result.json").read_text())
    assert result["void"] and result["openings_used"] == [0, 1, 2]


class FullDisk:
    """A file that takes some games, then fails, and fails again on closing."""

    def __init__(self, file, games):
        self.file, self.games = file, games

    def write(self, text):
        self.games -= 1
        if self.games < 0:
            raise OSError("disk full")
        return self.file.write(text)

    def flush(self):
        self.file.flush()

    def close(self):
        self.file.close()
        raise OSError("close failed")

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def disk_fills(monkeypatch, games):
    monkeypatch.setattr(run_match, "open", lambda *a: FullDisk(open(*a), games), raising=False)


@pytest.mark.parametrize("workers", [1, 4])
def test_a_failed_pgn_write_keeps_the_results(tmp_path, monkeypatch, workers):
    disk_fills(monkeypatch, 4)
    with pytest.raises(OSError, match="disk full"):
        decided(tmp_path, "random", workers, a="hunter", count=20)
    out = tmp_path / str(workers)
    result = json.loads((out / "result.json").read_text())
    assert result["void"] and "disk full" in result["void_reason"]
    games = result["games"] + result["beyond"]["games"]
    assert len(games) >= 6
    # a game is in one file or the other
    pgn = (out / "games.pgn").read_text() + "".join(g.get("pgn", "") for g in games)
    assert {f'[Round "{g["opening"]}.{2 - g["a_white"]}"]' in pgn for g in games} == {True}


def test_a_failed_pgn_close_keeps_the_results(tmp_path, monkeypatch):
    disk_fills(monkeypatch, 1000)
    with pytest.raises(OSError, match="close failed"):
        decided(tmp_path, "random", 4, a="hunter", count=6)
    result = json.loads((tmp_path / "4" / "result.json").read_text())
    assert result["void"] and result["openings_used"] == list(range(6))


@pytest.mark.parametrize("b, kind, scored", [("random", OSError, 6), ("broken", ValueError, 3)])
def test_a_failed_pool_shutdown_keeps_the_results(tmp_path, monkeypatch, b, kind, scored):
    class Pool(run_match.ProcessPoolExecutor):
        def __exit__(self, *exc):
            super().__exit__(*exc)
            raise OSError("shutdown failed")

    monkeypatch.setattr(run_match, "ProcessPoolExecutor", Pool)
    # the bug comes first where there is one, so it is the error to report
    with pytest.raises(kind, match="a bug|shutdown failed"):
        decided(tmp_path, b, 4, a="hunter", count=6)
    result = json.loads((tmp_path / "4" / "result.json").read_text())
    assert result["void"] and result["openings_used"] == list(range(scored))


def test_a_failed_pool_shutdown_does_not_hide_the_error(tmp_path, monkeypatch):
    class Pool(run_match.ThreadPoolExecutor):
        def __exit__(self, *exc):
            super().__exit__(*exc)
            raise OSError("shutdown failed")

    def interrupted(*args, **kwargs):
        raise KeyboardInterrupt

    monkeypatch.setattr(run_match, "ThreadPoolExecutor", Pool)
    monkeypatch.setattr(run_match, "wait", interrupted)
    with pytest.raises(KeyboardInterrupt):
        fake_match(tmp_path, [], 3)
    result = json.loads((tmp_path / "result.json").read_text())
    assert result["openings_used"] == [0] and "KeyboardInterrupt" in result["void_reason"]


def test_a_failed_engine_close_keeps_the_results(tmp_path):
    class Stuck(Random):
        def close(self):
            if hasattr(self, "board"):      # not the trial run before the match
                raise OSError("will not close")

    made = {"a": Random(), "b": Stuck()}
    with pytest.raises(OSError, match="will not close"):
        run_match.run_match("a", "b", OPENINGS, 0, 3, workers=1, out=tmp_path,
                            make=made.__getitem__)
    result = json.loads((tmp_path / "result.json").read_text())
    assert result["void"] and result["openings_used"] == [0, 1, 2]


def test_a_failed_result_write_does_not_hide_the_error(tmp_path, monkeypatch):
    def fail(*args, **kwargs):
        raise OSError("disk full")

    monkeypatch.setattr(Path, "write_text", fail)
    with pytest.raises(ValueError, match="a bug"):
        decided(tmp_path, "broken", 4, a="hunter", count=20)
