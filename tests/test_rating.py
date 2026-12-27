import math
import random
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
from rating import by_pairs, expected, fit, level, own_rating, pairs_of, refuse_unlike  # noqa: E402


def test_pairs_are_scored_from_our_side():
    games = [{"opening": o, "a_white": w, "result": r} for o, w, r in (
        (3, True, "1-0"), (3, False, "1-0"), (4, True, "1/2-1/2"), (4, False, "0-1"))]
    assert pairs_of({"games": games}) == [.5, .75]


def test_interval_by_pairs():
    score, lo, hi = by_pairs([1, .5, 0, .5])
    assert score == .5
    assert hi - .5 == pytest.approx(.5 - lo) == pytest.approx(1.959964 * math.sqrt((.5 / 3) / 4))


def test_one_level_is_rated_by_its_own_score():
    r = fit([(1800, [1, .5, 1, .5, .75, .75])])
    assert r["rating"] == pytest.approx(1800 + 400 * math.log10(3)) == pytest.approx(own_rating(1800, .75))
    assert r["p_agree"] is None


def test_levels_that_fit_the_scale_agree_and_others_do_not():
    fits = fit([(1800, [1, .5] * 100), (2000, [.75, .25] * 100)])
    slack = 400 * math.log10(3)     # 75% against 1800 and 50% against 2000: 1,991 and 2,000
    assert 1800 + slack < fits["rating"] < 2000 and fits["p_agree"] > .5
    assert fit([(1800, [.5] * 50 + [1, 0]), (2000, [.5] * 50 + [1, 0])])["p_agree"] < .001


def test_pairs_that_all_score_the_same_say_nothing_about_agreement():
    assert fit([(1800, [.5] * 4), (2000, [.5] * 4)])["p_agree"] is None
    assert fit([(1800, [.5] * 4), (2000, [.5, 0, 1, 0])])["p_agree"] is None


def result(**changed):
    none = {"illegal": 0, "crash": 0}
    return {"a": "core", "a_sha256": "c", "b": "stockfish:1800", "b_sha256": "s", "void": False,
            "forfeits": {"a": none, "b": none}, **changed}


def test_a_whole_level_counts_as_its_makers_measured_it():
    assert [level({"b": b}) for b in ("stockfish:1800", "stockfish:2000:12+0.1", "stockfish:skill0",
                                      "stockfish:skill3", "stockfish:skill4:12+0.1", "stockfish:skill19")] == [
        1800, 2000, 1320.1, 1742.3, 1922.9, 3191.1]


def test_levels_of_one_engine_and_one_stockfish_are_rated_together():
    refuse_unlike([result(), result(b="stockfish:2000")])
    refuse_unlike([result(), result(b="stockfish:2000", material_rule=True)])      # older results do not say
    refuse_unlike([result(b="stockfish:1800:12+0.1"), result(b="stockfish:2000:12+0.1")])


@pytest.mark.parametrize("changed, why", [
    ({"a": "colossus"}, "engine"), ({"a_sha256": "d"}, "engine"), ({"b_sha256": "t"}, "Stockfish"),
    ({"b": "stockfish:2000:12+0.1"}, "time"), ({"void": True}, "void"), ({"material_rule": False}, "material"),
    ({"forfeits": {"a": {"illegal": 0, "crash": 0}, "b": {"illegal": 0, "crash": 1}}}, "forfeit")])
def test_what_cannot_be_rated_together_is_refused(changed, why):
    with pytest.raises(ValueError, match=why):
        refuse_unlike([result(), result(**changed)])


def test_the_interval_holds_the_truth_as_often_as_it_says():
    """Pairs whose openings favour a colour: the games of a pair are not independent."""
    rng, held = random.Random(5), 0
    for _ in range(400):
        levels = []
        for elo in (1900, 2100):
            pairs = []
            for _ in range(100):
                bias = rng.gauss(0, 150)
                pairs.append(sum(rng.random() < expected(1980 + b, elo) for b in (bias, -bias)) / 2)
            levels.append((elo, pairs))
        r = fit(levels)
        held += r["lo95"] <= 1980 <= r["hi95"]
    assert .92 <= held / 400 <= .985
