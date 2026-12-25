#!/usr/bin/env python3
"""Does the opening book help? The engine with and without it, from the start position, against one that varies.

    book_match.py OUT [--count 8000] [--seed 20261228] [--workers 8]

All play the model at 4,100 nodes a move, about what the core reaches in its time. The opponent has no book, and its
first 5 moves are drawn: each as likely as the next of those that make_book.py expects, whose score at 2,000 nodes is
within 60 of the best. For every number and colour the engine plays twice against the same draws, with the book and
without, and what counts is the difference of the two. The book is looked up as the core does it. A pair of games that
repeats both games of one before is left out. Writes the games into OUT, which must not exist.
"""
from __future__ import annotations

import argparse
import json
import random
import statistics
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import chess

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "train")]
import make_book  # noqa: E402
from engines import ModelEngine  # noqa: E402
from run_match import Z95, play_game, score_stats  # noqa: E402

NODES = 4100
DRAWN = 5               # moves of the opponent
BOOK = HERE.parent / "6502/book.bin"


class BookEngine(ModelEngine):
    """With the book while self.on is set; self.used counts its moves in the game."""

    def __init__(self) -> None:
        super().__init__(str(make_book.MODEL), NODES, {})
        self.entries, self.on, self.used = dict(make_book.read(BOOK)), False, 0

    def new_game(self, opening, fen=None):
        super().new_game(opening, fen)
        self.used = 0

    def _search(self):
        if self.on:
            self._position()
            self._send("hash")
            wanted = self.entries.get(int(self.proc.stdout.readline().split()[1], 16) >> 8)
            for move in self.board.legal_moves:
                if make_book.code(move) == wanted:
                    self.used += 1
                    return move.uci(), 0
        return super()._search()


class VariedEngine(ModelEngine):
    """The opponent. self.random is set for each game."""

    def __init__(self) -> None:
        super().__init__(str(make_book.MODEL), NODES, {})
        self.model, self.known, self.random = make_book.Model(), {}, None

    def _search(self):
        if len(self.board.move_stack) // 2 >= DRAWN:
            return super()._search()
        position = make_book.key(self.board)
        if position not in self.known:
            self.known[position] = self.model.replies(position)
        return self.random.choice(self.known[position]), 0


_engines = None


def _pair(job):
    global _engines
    if not _engines:
        _engines = BookEngine(), VariedEngine()
    engine, opponent = _engines
    seed, number, white = job
    games = []
    for engine.on in (True, False):
        opponent.random = random.Random(f"{seed} {number} {white}")
        game = play_game(*((engine, opponent) if white else (opponent, engine)), [])
        if "forfeit" in game:
            raise RuntimeError(game["reason"])
        points = {"1-0": 1, "0-1": 0, "1/2-1/2": .5}[game["result"]]
        games.append({"points": points if white else 1 - points, "reason": game["reason"], "book": engine.used,
                      "moves": " ".join(m.uci() for m in game["board"].move_stack)})
    return {"number": number, "white": white, "games": games}


def summary(pairs: list[dict]) -> dict:
    """Of the distinct pairs: the score of each side of the comparison, and the difference with its 95% interval."""
    distinct = list({tuple(g["moves"] for g in p["games"]): p for p in reversed(pairs)}.values())
    result = {"pairs": len(pairs), "distinct": len(distinct)}
    for name, chosen in (("all", distinct), ("white", [p for p in distinct if p["white"]]),
                         ("black", [p for p in distinct if not p["white"]])):
        points = [[p["games"][i]["points"] for p in chosen] for i in range(2)]
        with_book, without = ({f: round(s, 4) for f, s in score_stats(*(side.count(x) for x in (1, .5, 0))).items()}
                              for side in points)
        gains = [a - b for a, b in zip(*points)]
        mean, error = statistics.fmean(gains), Z95 * statistics.stdev(gains) / len(gains) ** .5
        middle = statistics.fmean(points[0] + points[1])
        elo = 400 / 2.302585 / (middle * (1 - middle))      # for a point of score, where the scores lie
        result[name] = {"n": len(chosen), "with": with_book, "without": without,
                        "gain": round(mean, 4), "lo95": round(mean - error, 4), "hi95": round(mean + error, 4),
                        "elo": [round(elo * x, 1) for x in (mean, mean - error, mean + error)],
                        "same game": sum(p["games"][0]["moves"] == p["games"][1]["moves"] for p in chosen),
                        "book moves": round(statistics.fmean(p["games"][0]["book"] for p in chosen), 2)}
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path)
    parser.add_argument("--count", type=int, default=8000)
    parser.add_argument("--seed", type=int, default=20261228)
    parser.add_argument("--workers", type=int, default=8, choices=range(1, 9))
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    jobs = [(args.seed, number, white) for number in range(args.count) for white in (True, False)]
    with ProcessPoolExecutor(args.workers) as pool, open(args.out / "games.jsonl", "x") as file:
        pairs = []
        for pair in pool.map(_pair, jobs, chunksize=4):
            pairs.append(pair)
            file.write(json.dumps(pair) + "\n")
    text = json.dumps(summary(pairs), indent=1)
    (args.out / "result.json").write_text(text + "\n")
    print(text)


if __name__ == "__main__":
    main()
