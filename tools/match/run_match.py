#!/usr/bin/env python3
"""Paired match: every opening is played twice with colours swapped.

    run_match.py A B --openings FILE --offset N --count N [--workers 8]
                 [--sprt LO HI] [--play-on] [--out DIR]

Scores are from A's side. Engine specs: see engines.py. Writes games.pgn and
result.json into DIR, which must not hold any yet. A crash (timeouts included) or
illegal move by either side is scored as a loss but makes the run invalid as
evidence, and so does a loss on time of a side that the host gives a clock (":clock:" in its spec), as
that clock is to make one impossible. A program that keeps its own clock has just lost. If both sides count
cycles and A used more time than B over the match, each at the rate of its own processor, the run is
not at equal time. Exits 2 if the run is void, invalid or not at equal time. On an unexpected error it still writes the results so far, marked
void, and then fails.

A game ends as won when a side has been 500 centipawns of material ahead for 10 half-moves. With
--play-on that rule is off: every game goes on to mate or to a draw.

Pairs are scored in opening order, leaving out replaced openings, whatever order
they finish in: otherwise quick games would decide the SPRT. Scoring stops at the
pair that decides it. Games finished past that point, or past a pair that never
finished, are in games.pgn and under "beyond", and count for nothing but forfeits.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import statistics
import sys
import time
from collections import Counter
from concurrent.futures import (FIRST_COMPLETED, ProcessPoolExecutor,
                                ThreadPoolExecutor, wait)
from pathlib import Path

import chess
import chess.pgn

sys.path.insert(0, str(Path(__file__).resolve().parent))
from clock import OverTime  # noqa: E402
from engines import MAX_PLIES, make_engine  # noqa: E402
from make_openings import load_openings  # noqa: E402

VALUES = {chess.PAWN: 100, chess.KNIGHT: 300, chess.BISHOP: 300,
          chess.ROOK: 500, chess.QUEEN: 900}
ADJUDICATE_CP, ADJUDICATE_PLIES = 500, 10
MAX_REPLACED = .05
Z95 = 1.959964


class Void(Exception):
    """An opponent we cannot blame or score (Colossus stall)."""


def material(board: chess.Board) -> int:
    return sum(v * (len(board.pieces(p, chess.WHITE)) - len(board.pieces(p, chess.BLACK)))
               for p, v in VALUES.items())


def game_end(board: chess.Board, streak: int, max_plies: int = MAX_PLIES) -> tuple[str, str] | None:
    """(result, reason) if the game is over; streak is signed, + for White."""
    outcome = board.outcome()       # mate, stalemate, material, 5-fold, 75 moves
    if outcome:
        return outcome.result(), outcome.termination.name.lower()
    if board.is_repetition(3):      # has occurred; can_claim_draw() looks ahead
        return "1/2-1/2", "threefold"
    if board.is_fifty_moves():
        return "1/2-1/2", "fifty moves"
    if abs(streak) >= ADJUDICATE_PLIES:
        return ("1-0" if streak > 0 else "0-1"), "material"
    if len(board.move_stack) >= max_plies:
        return "1/2-1/2", f"{max_plies} half-moves"
    return None


def play_game(white, black, opening: list[str], fen: str | None = None,
              by_material: bool = True) -> dict:
    """Play one game; raises Void if an engine that cannot lose by failure fails."""
    board = chess.Board(fen) if fen else chess.Board()
    for uci in opening:
        board.push_uci(uci)
    sides = {chess.WHITE: white, chess.BLACK: black}
    costs = {chess.WHITE: [], chess.BLACK: []}
    streak, max_plies = 0, min(white.max_plies, black.max_plies)

    def done(result, reason, **forfeited):
        return {**forfeited, "result": result, "reason": reason, "plies": len(board.move_stack),
                "board": board, "white_costs": costs[chess.WHITE],
                "black_costs": costs[chess.BLACK],
                "white_answers": white.answers, "black_answers": black.answers}

    def call(colour, method, *args):
        engine = sides[colour]
        try:
            return getattr(engine, method)(*args)
        except engine.void_errors as e:
            raise Void(f"{type(e).__name__}: {e}") from e

    def forfeit(colour, kind, why):
        return done("0-1" if colour == chess.WHITE else "1-0", why,
                    forfeit=kind, forfeit_colour=colour)

    colour = chess.WHITE
    try:
        for colour in sides:
            call(colour, "new_game", opening, *([fen] if fen else []))
        while True:
            end = game_end(board, streak, max_plies)
            if end:
                return done(*end)
            colour = board.turn
            move, cost = call(colour, "go")
            costs[colour].append(cost)
            if move not in board.legal_moves:
                return forfeit(colour, "illegal", f"illegal move {move.uci()}")
            board.push(move)
            balance = material(board) if by_material else 0
            if balance >= ADJUDICATE_CP:
                streak = max(streak, 0) + 1
            elif balance <= -ADJUDICATE_CP:
                streak = min(streak, 0) - 1
            else:
                streak = 0
            colour = board.turn
            # The time that passed, in the cycles of the side that may have thought in it.
            cost = cost * sides[colour].hz // sides[not colour].hz
            if game_end(board, streak, max_plies):
                call(colour, "end", move.uci())
            else:
                call(colour, "push", move.uci(), cost)
    except Void:
        raise
    except OverTime as e:
        return forfeit(colour, "time", str(e))
    except Exception as e:
        if sides[colour].void_errors:
            raise                   # a bug here, not a result
        return forfeit(colour, "crash", f"crash: {type(e).__name__}: {e}")


def score_stats(w: int, d: int, l: int) -> dict:
    """Score, 95% Wilson interval and Elo (None if the score is 0 or 1)."""
    n = w + d + l
    if not n:
        return {"score": None, "lo95": None, "hi95": None, "elo": None}
    p = (w + d / 2) / n
    centre = p + Z95 ** 2 / (2 * n)
    half = Z95 * math.sqrt(p * (1 - p) / n + Z95 ** 2 / (4 * n * n))
    scale = 1 + Z95 ** 2 / n
    elo = -400 * math.log10(1 / p - 1) if 0 < p < 1 else None
    return {"score": p, "lo95": max(0.0, (centre - half) / scale),
            "hi95": min(1.0, (centre + half) / scale), "elo": elo}


def sprt(w, d, l, lo, hi, alpha=.05, beta=.05) -> str:
    """Trinomial GSPRT of elo=hi ("accept") against elo=lo ("reject")."""
    games = w + d + l
    w, d, l = w + .5, d + .5, l + .5        # keeps the variance above zero
    n = w + d + l
    mean = (w + d / 2) / n
    variance = (w + d / 4) / n - mean ** 2
    s0, s1 = (1 / (1 + 10 ** (-elo / 400)) for elo in (lo, hi))
    llr = games * (s1 - s0) * (2 * mean - s0 - s1) / (2 * variance)
    if llr >= math.log((1 - beta) / alpha):
        return "accept"
    if llr <= math.log(beta / (1 - alpha)):
        return "reject"
    return "continue"


_engines: tuple = ()
_by_material = True


def _init(make, a, b, by_material):
    global _engines, _by_material
    _engines, _by_material = (make(a), make(b)), by_material


def _pgn(game: dict, names: list[str], index: int, number: int, settings: list[str]) -> str:
    pgn = chess.pgn.Game.from_board(game.pop("board"))
    pgn.headers.update({"Event": "match", "Round": f"{index}.{number}",
                        "White": names[0], "Black": names[1],
                        "Result": game["result"], "Termination": game["reason"]})
    pgn.headers.update({f"{side}Settings": text for side, text in zip(("White", "Black"), settings)
                        if text})
    return f"{pgn}\n\n"


def _play_pair(index: int, opening: list[str], names: tuple[str, str]) -> dict:
    """Both colours of one opening, or the reason it must be replaced."""
    before = [e.counters() for e in _engines]
    games, stall = [], None
    try:
        for number, a_white in enumerate((True, False), 1):
            order = (0, 1) if a_white else (1, 0)
            game = play_game(*(_engines[i] for i in order), opening, by_material=_by_material)
            game["a_white"] = a_white
            if "forfeit" in game:
                colour = game.pop("forfeit_colour")
                game["forfeit_by"] = "a" if (colour == chess.WHITE) == a_white else "b"
            game["pgn"] = _pgn(game, [names[i] for i in order], index, number,
                               [_engines[i].settings for i in order])
            games.append(game)
    except Void as e:
        stall = str(e)
    counters = {}
    for engine, old in zip(_engines, before):
        for key, value in engine.counters().items():
            counters[key] = counters.get(key, 0) + value - old[key]
    return {"index": index, "games": games, "stall": stall, "counters": counters}


def _cost(values: list[int]) -> dict:
    if not values:
        return {"moves": 0, "total": 0, "median": None, "mean": None, "max": None}
    return {"moves": len(values), "total": sum(values),
            "median": statistics.median(values),
            "mean": round(statistics.fmean(values)), "max": max(values)}


def no_evidence(r: dict) -> dict:
    """The forfeits that make the run no evidence, by side. A loss on time by the program's own clock is a
    result as any other; by a clock of the host it is a fault, as that keeps every move within the time."""
    faults = {side: {kind: n for kind, n in kinds.items() if n and (kind != "time" or ":clock:" in r[side])}
              for side, kinds in r["forfeits"].items()}
    return {side: kinds for side, kinds in faults.items() if kinds}


def summary(r: dict) -> str:
    """The result without the per-game detail, led by anything that spoils it."""
    lines = []
    if r["void"]:
        lines.append(f"VOID: {r['void_reason']}")
    if faults := no_evidence(r):
        lines.append(f"INVALID: crashes, illegal moves or losses on time {json.dumps(faults)}; "
                     "this result is not evidence of strength. Fix them and rerun.")
    for side, kinds in r["forfeits"].items():
        if kinds.get("time"):
            lines.append(f"LOST ON TIME: {side} in {kinds['time']} games; "
                         + ("the clock of the host is to make that impossible." if ":clock:" in r[side] else
                            "by its own clock, so each is counted as its loss."))
    if r["equal_time"] is False:
        lines.append(f"NOT AT EQUAL TIME: {r['a_cost']['total']} cycles at {r['a_hz']} a second against "
                     f"{r['b_cost']['total']} at {r['b_hz']}; "
                     "this result is not evidence. Lower the limit of A.")
    short = {k: v for k, v in r.items() if k not in ("games", "openings_used")}
    short["beyond"] = {k: len(v) for k, v in r["beyond"].items()}
    lines.append(json.dumps(short, indent=1))
    return "\n".join(lines)


def _say(text: str) -> None:
    """Progress for whoever watches; the match goes on if nobody can."""
    try:
        print(text, file=sys.stderr, flush=True)
    except (OSError, ValueError):       # the reader has gone, or it is closed
        pass


def _sha256(path: str | Path | None) -> str | None:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest() if path else None


def run_match(a: str, b: str, openings: list[list[str]], offset: int, count: int,
              workers: int = 8, sprt_bounds=None, out: Path | None = None,
              make=make_engine, openings_file: Path | None = None,
              by_material: bool = True) -> dict:
    if count < 1 or offset + count > len(openings):
        raise ValueError(f"need openings {offset}..{offset + count - 1}, "
                         f"file has {len(openings)}")
    out = Path(out or Path(__file__).resolve().parents[2] / "build" / "match")
    out.mkdir(parents=True, exist_ok=True)
    for name in ("games.pgn", "result.json"):
        if (out / name).exists():
            raise FileExistsError(f"{out / name} exists; choose another --out")
    hashes, runners, units, rates, predicts = [], [], [], [], []   # taken before play: a rebuild may replace a file
    for spec in (a, b):
        engine = make(spec)     # bad spec or failed build: stop before playing
        engine.close()
        hashes.append(_sha256(engine.binary))
        runners.append(_sha256(engine.runner))
        units.append(engine.unit)
        rates.append(engine.hz)
        predicts.append(engine.predicts)
    if any(predicts) and units != ["cycles"] * 2:
        raise ValueError("prediction needs an opponent that counts cycles")
    openings_hash = _sha256(openings_file)
    started = time.time()
    # Stalled openings are replaced by the next ones in the file, so the openings
    # scored are the first `count` that did not stall, however the timing falls.
    queue, spare = list(range(offset, offset + count)), offset + count
    finished: dict[int, dict] = {}      # by opening, stalled ones included
    upto = offset                       # openings before this one are settled
    pairs, verdict, void, error = [], None, None, None
    counters = {"retypes": 0, "best_line": 0}
    wdl = [0, 0, 0]
    forfeits = {side: {"illegal": 0, "crash": 0} for side in "ab"}
    running = set()

    def collect(future) -> None:
        """Record a finished pair and score every pair that is now in turn."""
        nonlocal spare, upto, verdict, void, error
        try:
            pair = future.result()
        except BaseException as e:      # a bug, or Ctrl-C passed on by a worker
            error = error or e
            return
        finished[pair["index"]] = pair
        for key, value in pair["counters"].items():
            counters[key] += value
        for game in pair["games"]:      # including games about to be discarded
            if "forfeit" in game:
                side = forfeits[game["forfeit_by"]]
                side[game["forfeit"]] = side.get(game["forfeit"], 0) + 1
        stalls = sum(bool(p["stall"]) for p in finished.values())
        if pair["stall"]:
            if stalls > MAX_REPLACED * count:
                void = f"{stalls} of {count} openings replaced"
            elif spare >= len(openings):
                void = "no openings left to replace a stalled one"
            else:
                queue.append(spare)
                spare += 1
        while upto in finished and not verdict:
            next_pair = finished[upto]
            upto += 1
            if next_pair["stall"]:
                continue
            pairs.append(next_pair)
            for game in next_pair["games"]:
                points = {"1-0": 1, "0-1": -1, "1/2-1/2": 0}[game["result"]]
                wdl[1 - (points if game["a_white"] else -points)] += 1
            if sprt_bounds:
                v = sprt(*wdl, *sprt_bounds)
                verdict = None if v == "continue" else v
        _say(f"{len(pairs)}/{count} pairs  +{wdl[0]} ={wdl[1]} -{wdl[2]}"
             f"  finished {len(finished) - stalls}  replaced {stalls}")
        # Last, as it can fail. Moves that did not reach the file stay in the
        # game, and so in result.json.
        if not pair["stall"]:
            for game in pair["games"]:
                pgn.write(game["pgn"])
            pgn.flush()
            for game in pair["games"]:
                del game["pgn"]

    pool_type = ThreadPoolExecutor if workers == 1 else ProcessPoolExecutor
    pgn = open(out / "games.pgn", "x")
    # Nothing from here to the writing of result.json may raise. The first error
    # is kept, and raised at the end.
    try:
        with pool_type(workers, initializer=_init, initargs=(make, a, b, by_material)) as pool:
            try:
                while True:
                    while queue and len(running) < workers and not (void or verdict or error):
                        i = queue.pop(0)
                        running.add(pool.submit(_play_pair, i, openings[i], (a, b)))
                    if not running:
                        break
                    for future in wait(running, return_when=FIRST_COMPLETED).done:
                        running.remove(future)
                        collect(future)
            except BaseException as e:      # Ctrl-C too
                error = error or e
            if workers == 1:
                for engine in pool.submit(lambda: _engines).result():
                    engine.close()
    except BaseException as e:
        error = error or e
    for future in running:              # finished while the pool shut down
        try:
            if future.done():           # not if a second Ctrl-C cut that short
                collect(future)
        except BaseException as e:
            error = error or e
    try:
        pgn.close()
    except BaseException as e:
        error = error or e
    if verdict:         # stalls past that pair do not touch it
        void = None
    if error:
        void = f"aborted by {type(error).__name__}: {error}"
    replaced = [{"opening": i, "reason": p["stall"]} for i, p in sorted(finished.items())
                if p["stall"]]
    beyond = {"games": [{"opening": i, **game} for i, p in sorted(finished.items())
                        if i >= upto and not p["stall"] for game in p["games"]],
              "replaced": [r for r in replaced if r["opening"] >= upto]}
    replaced = [r for r in replaced if r["opening"] < upto]
    # The check in collect() can only abort early; a run stopped by SPRT scored
    # fewer openings than planned.
    if not void and len(replaced) > MAX_REPLACED * len(pairs):
        void = f"{len(replaced)} replaced against {len(pairs)} openings scored"
    spoiled = void or no_evidence({"a": a, "b": b, "forfeits": forfeits})
    a_costs, b_costs, games = [], [], []
    for pair in pairs:
        for game in pair["games"]:
            white, black = game["white_costs"], game["black_costs"]
            a_costs += white if game["a_white"] else black
            b_costs += black if game["a_white"] else white
            games.append({"opening": pair["index"], **game})
    result = {
        "a": a, "b": b, "a_sha256": hashes[0], "b_sha256": hashes[1],
        "a_runner_sha256": runners[0], "b_runner_sha256": runners[1],
        "openings_file": str(openings_file) if openings_file else None,
        "openings_sha256": openings_hash,
        "material_rule": by_material,
        "w": wdl[0], "d": wdl[1], "l": wdl[2],
        **score_stats(*wdl),
        "sprt": ("invalid" if spoiled else verdict or "continue") if sprt_bounds else None,
        "void": void is not None, "void_reason": void,
        "openings_used": [p["index"] for p in pairs],
        "replaced": replaced,
        **counters,
        "forfeits": forfeits,
        "end_reasons": dict(Counter(g.get("forfeit", g["reason"]) for g in games)),
        "a_cost": _cost(a_costs), "b_cost": _cost(b_costs),
        "a_hz": rates[0], "b_hz": rates[1],
        "equal_time": sum(a_costs) * rates[1] <= sum(b_costs) * rates[0] if units == ["cycles"] * 2 else None,
        "seconds": round(time.time() - started, 1), "games": games, "beyond": beyond,
    }
    try:
        (out / "result.json").write_text(json.dumps(result, indent=1) + "\n")
    except BaseException as e:
        raise error or e
    if error:
        _say(f"VOID: {void}; the results so far are in {out}")
        raise error
    return result


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--openings", type=Path, required=True)
    p.add_argument("--offset", type=int, default=0)
    p.add_argument("--count", type=int, required=True)
    p.add_argument("--workers", type=int, default=8, choices=range(1, 19))
    p.add_argument("--sprt", type=float, nargs=2, metavar=("LO", "HI"))
    p.add_argument("--play-on", action="store_true")
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    r = run_match(args.a, args.b, load_openings(args.openings), args.offset,
                  args.count, args.workers, args.sprt, args.out,
                  openings_file=args.openings, by_material=not args.play_on)
    print(summary(r))
    sys.exit(2 if r["void"] or no_evidence(r) or r["equal_time"] is False else 0)


if __name__ == "__main__":
    main()
