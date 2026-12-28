"""The tournament clock of the host: tools/match/clock.py, and the 6502 core on it."""
import json
import random
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
import clock  # noqa: E402
import engines  # noqa: E402
import run_match as runner  # noqa: E402
from clock import CPU_HZ, Clock, OverTime  # noqa: E402
from run_match import no_evidence, play_game, run_match, summary  # noqa: E402
from test_match import IMAGE, IRQ, JIFFY, Random, core, numbers, play  # noqa: E402,F401
from test_match import ask as match_ask  # noqa: E402

RULES = "40/7200+20/3600"
HOURS = 3600 * CPU_HZ


def test_the_time_of_a_move_is_the_usual_or_a_part_of_what_is_left():
    c = Clock(RULES, 0)
    assert (c.left, c.to_go) == (2 * HOURS, 40)
    assert c.usual(100) == 100 and c.usual(10 * HOURS) == 2 * HOURS // 41
    c = Clock(RULES, 39)                                # the last move before the control
    assert c.to_go == 1 and c.usual(10 * HOURS) == HOURS


def test_time_is_added_at_a_control_and_what_is_left_is_kept():
    c = Clock(RULES, 38)
    c.charge(HOURS)
    assert (c.left, c.to_go) == (HOURS, 1)
    c.charge(HOURS // 2)
    assert (c.left, c.to_go) == (HOURS // 2 + HOURS, 20) and c.at_controls == [HOURS // 2]
    for _ in range(20):
        c.charge(0)
    assert (c.left, c.to_go) == (HOURS // 2 + 2 * HOURS, 20)


def test_the_moves_of_the_opening_count_but_take_no_time():
    assert Clock(RULES, 4).to_go == 36 and Clock(RULES, 4).left == 2 * HOURS
    late = Clock(RULES, 45)                             # an opening past a control has the time of it
    assert late.to_go == 15 and late.left == 3 * HOURS


def test_moves_that_all_take_twice_the_usual_never_overstep():
    for usual in (1, HOURS // 20, 10 * HOURS):
        for opening in range(40):
            c = Clock(RULES, opening)
            for _ in range(150):
                c.charge(2 * c.usual(usual))
                assert c.left >= 0
    rng = random.Random(1)
    c = Clock("3/1+2/1", 0)
    for _ in range(5000):
        c.charge(rng.randint(0, 2 * c.usual(10 * HOURS)))


def test_an_overstep_is_an_error_that_says_so():
    c = Clock(RULES, 39)
    c.charge(2 * HOURS)                                 # to the last cycle is in time
    with pytest.raises(OverTime, match="move 41 .*1 cycles over"):
        c.charge(HOURS + 1)


@pytest.mark.parametrize("wrong", ["", "40", "40/0", "0/7200", "40/7200+", "40/7200+20", "a/b", "-1/5"])
def test_a_clock_that_makes_no_sense_is_refused(wrong):
    with pytest.raises(ValueError):
        Clock(wrong, 0)


def asm(monkeypatch, spec, takes):
    """An AsmEngine whose core answers with the first legal move after takes(U) cycles."""
    monkeypatch.setattr(engines.os, "access", lambda *_: True)
    engine, sent = engines.make_engine(spec), []

    def readline():
        usual = int(sent[-1].split()[2])
        move = min(m.uci() for m in engine.board.legal_moves)
        return f"move {move} nodes 1 cycles {takes(usual)}\n"
    monkeypatch.setattr(engines.subprocess, "Popen", lambda *_, **__: SimpleNamespace(
        stdin=SimpleNamespace(write=lambda text: sent.append(text.strip()), flush=lambda: None),
        stdout=SimpleNamespace(readline=readline), poll=lambda: None, kill=lambda: None,
        communicate=lambda *_, **__: None))
    return engine, sent


def test_the_spec_with_a_clock(monkeypatch):
    engine, sent = asm(monkeypatch, f"asm:x/core:177344640:uneven:0.9:clock:{RULES}", lambda usual: 2 * usual)
    engine.new_game("e2e4 e7e5 g1f3 b8c6 f1b5".split())     # Black, with 2 moves of the opening
    engine.go()
    assert sent[-1] == f"go uneven {round(177344640 * .9)}"
    assert engine.answers[-1].endswith(f" left {2 * HOURS - 2 * round(177344640 * .9)}")
    left = 2 * HOURS - 2 * round(177344640 * .9)
    engine.push(min(m.uci() for m in engine.board.legal_moves))
    engine.go()
    assert sent[-1] == f"go uneven {min(round(177344640 * .9), left // 38)}"
    engine.new_game([])                                     # another game, another clock
    engine.go()
    assert engine.clock.to_go == 39
    for wrong in ("asm:x/core:14000000:uneven:0.9:clock:", "asm:x/core:14000000:uneven:0.9:clock:40",
                  "asm:x/core:14000000:clock:40/7200"):
        with pytest.raises(ValueError):
            engines.make_engine(wrong)


@pytest.mark.parametrize("opening, white, black", [("e2e4 e7e5", 1, 1), ("e2e4 e7e5 g1f3", 2, 1)])
def test_an_opening_of_odd_length_has_one_move_more_of_white(monkeypatch, opening, white, black):
    opening = opening.split()
    for side, played in ((True, white), (False, black)):
        engine, _ = asm(monkeypatch, f"asm:x/core:177344640:uneven:0.9:clock:{RULES}", lambda usual: usual)
        engine.new_game(opening)
        if engine.board.turn != side:
            engine.push(min(m.uci() for m in engine.board.legal_moves))
        engine.go()
        assert engine.clock.to_go == 40 - played - 1
        cost = [HOURS // 60] * (40 - played)            # to the control, and not one move more
        game = {"opening": 0, "a_white": side, "white_costs": cost, "black_costs": cost}
        assert clock.report({"games": [game]}, [opening], RULES)["a"]["controls"] == 1
        game["white_costs"] = game["black_costs"] = cost[1:]
        assert clock.report({"games": [game]}, [opening], RULES)["a"]["controls"] == 0


def test_without_a_clock_nothing_is_changed(monkeypatch):
    engine, sent = asm(monkeypatch, "asm:x/core:14000000:uneven:0.9", lambda usual: 5)
    engine.new_game([])
    engine.go()
    assert sent[-1] == "go uneven 12600000" and engine.answers == ["move a2a3 nodes 1 cycles 5"]


def test_an_overstep_loses_and_is_told_loudly(monkeypatch, tmp_path):
    engine, _ = asm(monkeypatch, f"asm:x/core:177344640:uneven:0.9:clock:{RULES}", lambda usual: 3 * HOURS)
    game = play_game(engine, Random(), ["e2e4", "e7e5"])
    assert (game["result"], game["forfeit"]) == ("0-1", "time") and "over" in game["reason"]

    result = overstep(tmp_path, f"asm:x/core:177344640:uneven:0.9:clock:{RULES}")
    assert result["l"] == 2 and result["forfeits"]["a"]["time"] == 2 and result["forfeits"]["b"] == {"illegal": 0, "crash": 0}
    said = summary(result)
    assert "INVALID" in said and "LOST ON TIME" in said and "the clock of the host" in said and no_evidence(result)
    assert result["end_reasons"] == {"time": 2} and result["sprt"] == "invalid"


def overstep(out, spec):
    """A match in which the side of that spec loses each game on time at its second move."""
    class Late(Random):
        def new_game(self, *args):
            super().new_game(*args)
            self.moves = 0

        def go(self):
            self.moves += 1
            if self.moves == 2:
                raise OverTime("1 cycles over")
            return super().go()
    return run_match(spec, "other", [["e2e4", "e7e5"]], 0, 1, workers=1, sprt_bounds=(0, 300), out=out,
                     make=lambda name: Late() if name == spec else Random())


@pytest.mark.parametrize("spec", ["quirkafleeg:tournament", "leo:tournament"])
def test_a_program_that_loses_by_its_own_clock_has_just_lost(tmp_path, spec):
    result = overstep(tmp_path, spec)
    said = summary(result)
    assert result["l"] == 2 and result["forfeits"]["a"]["time"] == 2 and not no_evidence(result)
    assert "INVALID" not in said and "clock of the host" not in said
    assert "LOST ON TIME" in said and "counted as its loss" in said and result["sprt"] == "continue"


@pytest.mark.parametrize("spec, status", [("leo:tournament", 0), (f"asm:x/core:1:uneven:1:clock:{RULES}", 2)])
def test_the_exit_code_after_a_loss_on_time(monkeypatch, tmp_path, spec, status):
    result = overstep(tmp_path, spec)
    monkeypatch.setattr(runner, "run_match", lambda *_, **__: result)
    monkeypatch.setattr(runner, "load_openings", lambda file: [])
    monkeypatch.setattr(sys, "argv", ["run_match.py", spec, "other", "--openings", "x", "--count", "1"])
    with pytest.raises(SystemExit) as end:
        runner.main()
    assert end.value.code == status


def test_the_other_faults_of_a_program_with_a_clock_are_still_faults():
    result = {"a": "asm:x/core:1:uneven:1:clock:40/7200", "b": "leo:tournament",
              "forfeits": {"a": {"illegal": 0, "crash": 0}, "b": {"illegal": 0, "crash": 1, "time": 3}}}
    assert no_evidence(result) == {"b": {"crash": 1}}


@pytest.mark.parametrize("spec", [f"asm:x/core:177344640:uneven:0.9:clock:{RULES}", "leo:tournament"])
def test_the_report_has_a_move_that_lost_on_time(tmp_path, spec):
    """Its cost is not in the result, as no such move was made."""
    said = clock.report(overstep(tmp_path, spec), [["e2e4", "e7e5"]], RULES)
    assert said["a"]["oversteps"] == 2 and sorted(said["a"]["games_over"]) == [(0, "black"), (0, "white")]
    assert said["b"]["oversteps"] == 0


def test_the_core_on_a_short_clock(core):  # noqa: F811
    """Real searches that want more than there is: none over the time, and nearly all of it is used."""
    engine, other = engines.make_engine(f"asm:{IMAGE}:9000000:uneven:1:clock:6/12+3/6"), Random()
    try:
        game = play_game(other, engine, ["e2e4", "e7e5", "g1f3", "b8c6"], by_material=False)
        costs = game["black_costs"]
        assert "forfeit" not in game and len(costs) >= 10
        at = clock.at_controls("6/12+3/6", 2, costs)
        assert len(at) >= 2 and all(0 <= left < 6 * CPU_HZ for left in at)
    finally:
        engine.close()


def test_the_report_of_a_match(tmp_path):
    games = [{"opening": 0, "plies": 86, "a_white": True, "result": "1-0",
              "white_costs": [HOURS // 25] * 41, "black_costs": [HOURS // 15] * 41},
             {"opening": 0, "plies": 14, "a_white": False, "result": "1-0", "white_costs": [5] * 5, "black_costs": [5] * 5}]
    said = clock.report({"games": games}, [["e2e4", "e7e5", "g1f3", "b8c6"]], RULES)
    assert said["a"]["oversteps"] == 0 and said["a"]["controls"] == 1
    assert said["a"]["least"] == pytest.approx(7200 - 38 * 144, abs=1) and said["a"]["games_over"] == []
    assert said["b"]["oversteps"] == 1 and said["b"]["games_over"] == [(0, "black")]
    assert json.dumps(said)


# ---- a faster processor ----

FAST = 5 * CPU_HZ + 1           # no whole number of cycles to the jiffy


def test_a_clock_at_another_rate_has_the_same_seconds():
    c = Clock(RULES, 39, FAST)
    assert c.left == 7200 * FAST
    c.charge(7200 * FAST)
    assert c.left == 3600 * FAST and c.at_controls == [0]
    with pytest.raises(OverTime):
        c.charge(3600 * FAST + 1)


def test_the_report_has_the_rate_of_each_side():
    cost = [7200 * CPU_HZ // 40] * 40
    game = {"opening": 0, "a_white": True, "white_costs": cost, "black_costs": cost}
    said = clock.report({"a": f"asm:x:1:hz:{2 * CPU_HZ}", "b": "leo:tournament", "games": [game]}, [[]], RULES)
    assert said["a"]["least"] == 3600 and said["b"]["least"] == 0


def test_the_spec_with_a_rate(monkeypatch):
    engine, sent = asm(monkeypatch, f"asm:x/core:900000000:uneven:0.9:clock:{RULES}:hz:{FAST}", lambda usual: usual)
    engine.new_game([])
    engine.go()
    usual = min(810_000_000, 7200 * FAST // 41)
    assert f"option hz {FAST}" in sent and sent[-1] == f"go uneven {usual}"
    assert engine.clock.left == 7200 * FAST - usual and f"{FAST} cycles a second" in engine.settings
    plain, _ = asm(monkeypatch, "asm:x/core:14000000", None)
    assert plain.hz == CPU_HZ and not plain.options and not plain.settings
    with pytest.raises(ValueError):
        engines.make_engine("asm:x/core:14000000:hz:")


def test_equal_time_is_by_the_clock_on_the_wall(tmp_path):
    """And a side is told of the other's time in its own cycles."""
    told = []

    class Side(Random):
        unit = "cycles"

        def __init__(self, hz, cost):
            super().__init__()
            self.hz, self.cost = hz, cost

        def go(self):
            return super().go()[0], self.cost

        def push(self, uci, cost=0):
            told.append((self.hz, cost))
            super().push(uci)

    for n, cost in enumerate((50, 51)):
        result = run_match("a", "b", [[]], 0, 1, workers=1, out=tmp_path / str(n),
                           make={"a": Side(5000, cost), "b": Side(1000, 10)}.__getitem__)
        a, b = result["a_cost"], result["b_cost"]
        assert result["equal_time"] is (a["total"] * 1000 <= b["total"] * 5000)
        assert (result["a_hz"], result["b_hz"]) == (5000, 1000)
        assert ("NOT AT EQUAL TIME" in summary(result)) == (result["equal_time"] is False)
    assert a["moves"] == b["moves"] and result["equal_time"] is False
    assert set(told) == {(5000, 50), (1000, 10)}


def test_the_interrupts_keep_their_time_on_a_faster_core(core):      # noqa: F811
    """As many cycles for the same search but for the interrupts, which come after five times as many."""
    ask = ["new", "position startpos", "go cycles 14000000 nodes 300"]
    slow, fast = (numbers(match_ask(core, lines)[0]) for lines in (ask, [f"option hz {FAST}", *ask]))
    assert slow["nodes"] == fast["nodes"] == 300
    assert slow["cycles"] - slow["interrupts"] * IRQ == fast["cycles"] - fast["interrupts"] * IRQ
    begun = [n for n in range(1000) if n * JIFFY * FAST // CPU_HZ <= fast["cycles"] - 7]
    assert fast["interrupts"] == len(begun) < slow["interrupts"]
    assert match_ask(core, [f"option hz {CPU_HZ}", *ask]) == match_ask(core, ask)


def test_three_minutes_at_five_megahertz_are_within_the_limit(core):     # noqa: F811
    lines = ["new", "position startpos moves e2e4 e7e5 g1f3 b8c6", "go uneven 450000000"]
    answer = numbers(match_ask(core, [f"option hz {FAST}", *lines])[0])
    assert 225_000_000 - 200_000 < answer["cycles"] <= 900_000_000
