#!/usr/bin/env python3
"""A rating on the scale of Stockfish's UCI_Elo, from matches against `stockfish:ELO`
or `stockfish:skillLEVEL`, which counts as its makers measured that level: MEASURED.

    rating.py DIR...        # each with the result.json of a match of the same engine

Maximum likelihood of one rating over all levels, a draw as half a win and half a loss, the
expected score 1 / (1 + 10^((ELO - rating) / 400)). The interval is by pairs of games: from how
the pairs of a level scatter, not from the formula. It holds the chance of the games alone, not
what the scale itself is worth.
"""
from __future__ import annotations

import json
import math
import re
import statistics
import sys
from collections import Counter
from pathlib import Path

Z95 = 1.959964
PER_ELO = math.log(10) / 400
# "Skill Level" 0 to 19 in the table of https://github.com/vondele/Stockfish/commit/a08b8d4e9711c2, whose
# error is 25 to 40 for each. UCI_Elo is a curve through these points.
MEASURED = (1320.1, 1467.6, 1608.4, 1742.3, 1922.9, 2203.7, 2363.2, 2499.5, 2596.2, 2702.8,
            2788.3, 2855.5, 2923.1, 2972.9, 3024.8, 3069.5, 3111.2, 3141.3, 3170.3, 3191.1)


def expected(rating: float, opponent: float) -> float:
    return 1 / (1 + 10 ** ((opponent - rating) / 400))


def points(game: dict) -> float:
    white = {"1-0": 1, "0-1": 0, "1/2-1/2": .5}[game["result"]]
    return white if game["a_white"] else 1 - white


def pairs_of(result: dict) -> list[float]:
    """The score of side A in each pair of games."""
    pairs: dict[int, list[float]] = {}
    for game in result["games"]:
        pairs.setdefault(game["opening"], []).append(points(game))
    assert all(len(p) == 2 for p in pairs.values())
    return [sum(p) / 2 for p in pairs.values()]


def by_pairs(pairs: list[float]) -> tuple[float, float, float]:
    """Score and its 95% interval."""
    score = statistics.fmean(pairs)
    half = Z95 * statistics.stdev(pairs) / math.sqrt(len(pairs))
    return score, score - half, score + half


def own_rating(opponent: float, score: float) -> float:
    if not 0 < score < 1:
        return math.copysign(math.inf, score - .5)
    return opponent + math.log(score / (1 - score)) / PER_ELO


def fit(levels: list[tuple[float, list[float]]]) -> dict:
    """levels: (UCI_Elo, the score of each pair). p_agree is how often levels that do fit the
    scale differ by as much as these, None for one level or one whose pairs all score the same."""
    total = sum(sum(pairs) for _, pairs in levels)
    lo, hi = -10_000.0, 10_000.0
    while hi - lo > 1e-6:
        middle = (lo + hi) / 2
        if sum(len(pairs) * expected(middle, elo) for elo, pairs in levels) < total:
            lo = middle
        else:
            hi = middle

    def error(some):
        slope = PER_ELO * sum(len(p) * expected(lo, e) * (1 - expected(lo, e)) for e, p in some)
        return math.sqrt(sum(len(p) * statistics.variance(p) for _, p in some)) / slope

    half = Z95 * error(levels)
    agree = None
    if len(levels) > 1 and all(statistics.variance(p) for _, p in levels):
        chi2 = sum(((statistics.fmean(p) - expected(lo, e)) ** 2 * len(p) / statistics.variance(p))
                   for e, p in levels)
        agree = _chi2_tail(chi2, len(levels) - 1)
    return {"rating": lo, "lo95": lo - half, "hi95": lo + half, "p_agree": agree}


def _chi2_tail(x: float, degrees: int) -> float:
    """P(chi-square > x), by the recurrence from 1 or 2 degrees."""
    if degrees % 2:
        tail, term, d = math.erfc(math.sqrt(x / 2)), math.sqrt(2 * x / math.pi) * math.exp(-x / 2), 1
    else:
        tail, term, d = math.exp(-x / 2), x / 2 * math.exp(-x / 2), 2
    while d < degrees:
        tail, d = tail + term, d + 2
        term *= x / d
    return tail


def describe(result: dict) -> str:
    """One match in lines: score, interval, colours, the time of both sides."""
    def wdl(games):
        n = Counter(points(g) for g in games)
        return f"+{n[1]} ={n[.5]} -{n[0]}"

    score, lo, hi = by_pairs(pairs_of(result))
    elo = level(result)
    games = result["games"]
    answers = [a for g in games for a in g["black_answers" if g["a_white"] else "white_answers"]]
    nodes, depths = ([int(re.search(rf"{word} (\d+)", a)[1]) for a in answers]
                     for word in ("nodes", "depth"))
    late = [int(found[1]) for a in answers if (found := re.search(r"late (\d+)", a))]
    ms = result["b_cost"]
    lines = [
        f"{result['a']} against {result['b']}: {wdl(games)}, {score:.1%} ({lo:.1%} to {hi:.1%} by pairs, "
        f"{result['lo95']:.1%} to {result['hi95']:.1%} Wilson), {own_rating(elo, score):.0f} "
        f"({own_rating(elo, lo):.0f} to {own_rating(elo, hi):.0f})",
        f"  White {wdl(g for g in games if g['a_white'])}, Black {wdl(g for g in games if not g['a_white'])}; "
        f"replaced {len(result['replaced'])}, forfeits {result['forfeits']}, void {result['void']}; "
        f"ends {result['end_reasons']}",
        f"  A a move: mean {result['a_cost']['mean']}, most {result['a_cost']['max']}, {result['a_cost']['moves']} moves",
        f"  Stockfish a move: mean {ms['mean']} ms, median {ms['median']}, most {ms['max']}; "
        f"depth median {statistics.median(depths)}, least {min(depths)}; nodes median {statistics.median(nodes):.0f}, "
        f"least {min(nodes)}; {sum(nodes) / max(1, ms['total']):.0f} nodes/ms; "
        f"late on {len(late)} moves of {ms['moves']}, most {max(late, default=0)} ms"]
    return "\n".join(lines)


def refuse_unlike(results: list[dict]) -> None:
    """One rating needs one engine and one Stockfish at one time control, and sound matches."""
    for what, key in (("engine", lambda r: (r["a"], r["a_sha256"])),
                      ("Stockfish", lambda r: r["b_sha256"]),
                      ("time control", lambda r: r["b"].split(":")[2:]),
                      ("material rule", lambda r: r.get("material_rule", True))):
        if any(key(r) != key(results[0]) for r in results):
            raise ValueError(f"not matches of one {what}")
    for r in results:
        if r["void"]:
            raise ValueError(f"void: {r['a']} against {r['b']}")
        if any(n for side in r["forfeits"].values() for n in side.values()):
            raise ValueError(f"forfeits: {r['a']} against {r['b']}")


def level(result: dict) -> float:
    strength = result["b"].split(":")[1]
    return MEASURED[int(strength[5:])] if strength.startswith("skill") else int(strength)


def main() -> None:
    results = [json.loads((Path(d) / "result.json").read_text()) for d in sys.argv[1:]]
    try:
        refuse_unlike(results)
    except ValueError as e:
        sys.exit(str(e))
    for result in results:
        print(describe(result))
    r = fit([(level(result), pairs_of(result)) for result in results])
    print(f"rating {r['rating']:.0f}, 95% {r['lo95']:.0f} to {r['hi95']:.0f}; "
          f"levels agree with p = {r['p_agree']}")


if __name__ == "__main__":
    main()
