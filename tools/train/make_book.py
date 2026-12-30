#!/usr/bin/env python3
"""Makes the opening book of the 6502 core from the engine playing itself from the start position. No other source.

    python3 tools/train/make_book.py OUT             write the book, src/book.bin
    EVAL=classic python3 tools/train/make_book.py OUT
                                                    that of Classic, src/book_classic.bin
    python3 tools/train/make_book.py OUT --lines     and print its positions: likelihood, move, line
    python3 tools/train/make_book.py OUT --grade     and what Stockfish says of each move; minutes; it changes nothing

There is a book for White and one for Black, in one file. The side with the book plays the model's move at
200,000 nodes. The other side plays, each as likely as the next, every move whose score, 2,000 nodes after it, is
within 60 of the best. The likeliest position of both gets the next entry, until there are 409.

Every search is one of its own, after "new", of the position alone: not of the way there. So a position has the
same move by any order of moves, and the file depends on nothing but the model: not on chance, time or the
number of workers.

The file: the number of entries, 2 bytes; then for each bits 8 to 31 of the position's hash, low byte first, and
the move as the parameter block of the core has it. The likeliest come first, which are so found soonest.
"""
from __future__ import annotations

import argparse
import heapq
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction
from itertools import count
from pathlib import Path
from threading import local

import chess
import chess.engine

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "match"))
from make_openings import STOCKFISH  # noqa: E402

MODEL = Path(__file__).resolve().parents[2] / "build" / os.environ.get("EVAL", "curve") / "model"
ENTRIES = 409
OWN_NODES, REPLY_NODES, WITHIN = 200_000, 2_000, 60
WORKERS = 8
PROMOTION = {None: 0, chess.QUEEN: 0, chess.ROOK: 0x08, chess.BISHOP: 0x80, chess.KNIGHT: 0x88}


def key(board: chess.Board) -> str:
    """All that makes a position: no clocks, and an en passant square only if such a capture is legal."""
    return board.epd()


def code(move: chess.Move) -> int:
    """As the core has it: from, then to with the promotion bits, as 0x88 squares."""
    start, to = (square + (square & 56) for square in (move.from_square, move.to_square))
    return start | (to | PROMOTION[move.promotion]) << 8


class Model:
    """Answers about positions, one process for each thread."""

    def __init__(self) -> None:
        self.own, self.processes = local(), []

    def ask(self, position: str, question: str) -> list[str]:
        if not hasattr(self.own, "process"):
            self.own.process = subprocess.Popen([MODEL], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            self.processes.append(self.own.process)
        process = self.own.process
        process.stdin.write(f"new\nposition fen {position} 0 1\n{question}\n")
        process.stdin.flush()
        answer = process.stdout.readline().split()
        if not answer:
            raise RuntimeError(f"the model does not answer: {position}")
        return answer

    def close(self) -> None:
        for process in self.processes:
            process.communicate()

    def place(self, position: str) -> int:
        return int(self.ask(position, "hash")[1], 16) >> 8

    def move(self, position: str) -> str:
        return self.ask(position, f"go nodes {OWN_NODES}")[1]

    def replies(self, position: str) -> list[str]:
        """What the other side may play."""
        board, scores = chess.Board(position + " 0 1"), {}
        for move in sorted(board.legal_moves, key=chess.Move.uci):
            board.push(move)
            scores[move.uci()] = -int(self.ask(key(board), f"go nodes {REPLY_NODES}")[3])
            board.pop()
        return [move for move, score in scores.items() if score >= max(scores.values()) - WITHIN]


def after(position: str, move: str) -> str:
    board = chess.Board(position + " 0 1")
    board.push_uci(move)
    return key(board)


def build(entries: int = ENTRIES, workers: int = WORKERS) -> list[tuple[int, chess.Move, str, float, str]]:
    """The entries in their order: place (the hash bits), move, position, likelihood, and the first line there."""
    model, start = Model(), key(chess.Board())

    def look(position: str):
        """What follows from a position of the side with the book: place, move, positions of its next turn."""
        move = model.move(position)
        reached = after(position, move)
        following = [(f"{move} {reply}", after(reached, reply)) for reply in model.replies(reached)]
        return model.place(position), move, following

    likelihood, line, order = {}, {}, {}        # of the positions met; order is that of their first meeting
    known, done, book, places = {}, {}, [], set()
    waiting, number = [], count()

    def meet(position: str, likely: Fraction, moves: str, way: frozenset) -> None:
        """One more way to a position. What it adds goes on to the positions behind it, if it has an entry."""
        if position in way or chess.Board(position + " 0 1").is_game_over():
            return
        likelihood[position] = likelihood.get(position, 0) + likely
        line.setdefault(position, moves)
        order.setdefault(position, next(number))
        if position not in done:
            heapq.heappush(waiting, (-likelihood[position], order[position], position))
        for more, following in done.get(position, ()):
            meet(following, likely / len(done[position]), f"{moves} {more}".strip(), way | {position})

    try:
        with ThreadPoolExecutor(workers) as pool:
            meet(start, Fraction(1), "", frozenset())
            first = model.replies(start)
            for move in first:
                meet(after(start, move), Fraction(1, len(first)), move, frozenset())
            while waiting and len(book) < entries:
                position = waiting[0][2]
                if position in done:            # an older, smaller likelihood of it
                    heapq.heappop(waiting)
                    continue
                if position not in known:       # work ahead: the result does not depend on it
                    ahead = [p for _, _, p in heapq.nsmallest(workers, waiting) if p not in known]
                    ahead = list(dict.fromkeys(ahead))
                    known.update(zip(ahead, pool.map(look, ahead)))
                likely = -heapq.heappop(waiting)[0]
                place, move, following = known[position]
                done[position] = ()
                if place in places:             # another position has these bits: this one stays out
                    continue
                places.add(place)
                book.append((place, chess.Move.from_uci(move), position, float(likely), line[position]))
                done[position] = following
                for more, next_position in following:
                    meet(next_position, likely / len(following), f"{line[position]} {more}".strip(),
                         frozenset([position]))
    finally:
        model.close()
    return book


def pack(book) -> bytes:
    entries = [place.to_bytes(3, "little") + code(move).to_bytes(2, "little") for place, move, *_ in book]
    return len(entries).to_bytes(2, "little") + b"".join(entries)


def read(path: Path) -> list[tuple[int, int]]:
    """Place and move code of every entry of a file."""
    data = Path(path).read_bytes()
    if len(data) != 2 + 5 * int.from_bytes(data[:2], "little"):
        raise ValueError(f"{path} is no book")
    return [(int.from_bytes(data[i:i + 3], "little"), int.from_bytes(data[i + 3:i + 5], "little"))
            for i in range(2, len(data), 5)]


def grade(book, nodes: int = 1_000_000) -> list[tuple[int, str, str, str]]:
    """For each entry what its move loses against Stockfish's own in centipawns, that move, and position and line."""
    def one(part):
        with chess.engine.SimpleEngine.popen_uci(STOCKFISH) as engine:
            engine.configure({"Threads": 1, "Hash": 64})
            graded = []
            for _, move, position, _, line in part:
                board, limit = chess.Board(position + " 0 1"), chess.engine.Limit(nodes=nodes)
                best = engine.analyse(board, limit, game=object())
                own = engine.analyse(board, limit, root_moves=[move], game=object())
                scores = [info["score"].relative.score(mate_score=10000) for info in (best, own)]
                graded.append((max(0, scores[0] - scores[1]), best["pv"][0].uci(), position, line))
            return graded
    with ThreadPoolExecutor(WORKERS) as pool:
        parts = list(pool.map(one, (book[i::WORKERS] for i in range(WORKERS))))
    return [parts[i % WORKERS][i // WORKERS] for i in range(len(book))]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path)
    parser.add_argument("--lines", action="store_true")
    parser.add_argument("--grade", action="store_true")
    args = parser.parse_args()
    book = build()
    args.out.write_bytes(pack(book))
    turns = [position.split()[1] for _, _, position, *_ in book]
    print(f"{len(book)} entries, {turns.count('w')} for White and {turns.count('b')} for Black, "
          f"{len(pack(book))} bytes")
    graded = grade(book) if args.grade else [None] * len(book)
    if args.lines or args.grade:
        for (_, move, _, likely, line), what in zip(book, graded):
            loss = f"{what[0]:5} {what[1]:5} " if what else ""
            print(f"{loss}{likely:.6f} {move.uci():5} {line}")


if __name__ == "__main__":
    main()
