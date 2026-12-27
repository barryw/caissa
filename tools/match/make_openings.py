"""Write a match opening set: seeded random legal play, filtered for balance.

    make_openings.py NAME COUNT [SEED]

The sets were made in this order: openings_tune.txt 400, openings_final.txt 600,
openings_selfplay.txt 4000, openings_asm.txt 400, openings_strength.txt 2000. Each continues the same
random stream, leaving out every position that ends an opening of a set already
in this directory. After them came openings_long.txt 100 20261224, with its own seed
and leaving out the same positions; then openings_confirm.txt 1000 20261225,
openings_speed.txt 400 20261227, openings_rating.txt 820 20261229, openings_uneven.txt 1300
20261234, openings_levels.txt 320 20261235, openings_tournament.txt 240 20261236,
openings_delivered.txt 400 20261237, openings_quirkafleeg.txt 700 20261238, openings_leo.txt 720
20261241 and openings_chessxl.txt 800 20261251 in the same way. openings_chesscard.txt 760 20261261 and
openings_chessxl_reu.txt 500 20261271, the last, were made on two branches, each leaving out all sets before it.
A set that exists is never written again: results refer to its lines by number.

Stockfish only rejects lopsided positions; no book or database is used. Output
depends on the seed, the node budget and the Stockfish version (built with 19),
not on the worker count or timing.
"""
from __future__ import annotations

import argparse
import os
import random
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from queue import Queue

import chess
import chess.engine

STOCKFISH = os.environ.get("STOCKFISH", "/opt/homebrew/bin/stockfish")
SEED = 20261222
NODES = 200_000
MAX_CP = 60
WORKERS = 8
HERE = Path(__file__).resolve().parent / "openings"


def load_openings(path: Path) -> list[list[str]]:
    return [line.split() for line in Path(path).read_text().splitlines()]


def known_positions() -> set[str]:
    """The final position of every opening already in a set."""
    known = set()
    for path in HERE.glob("openings_*.txt"):
        for line in load_openings(path):
            board = chess.Board()
            for uci in line:
                board.push_uci(uci)
            known.add(board.epd())
    return known


def candidates(known: set[str], seed: int = SEED):
    """Endless open positions reached by random play, distinct and not in known."""
    rng = random.Random(seed)
    seen = set(known)
    while True:
        board = chess.Board()
        for _ in range(rng.randint(4, 8)):
            moves = list(board.legal_moves)
            if not moves:
                break
            board.push(rng.choice(moves))
        else:
            if not board.is_check() and not board.is_game_over() \
                    and board.epd() not in seen:
                seen.add(board.epd())
                yield board


def make(name: str, count: int, seed: int = SEED) -> None:
    path = HERE / name
    if path.exists():
        raise FileExistsError(f"{path} exists")
    source = candidates(known_positions(), seed)
    engines: Queue = Queue()
    for _ in range(WORKERS):
        engine = chess.engine.SimpleEngine.popen_uci(STOCKFISH)
        engine.configure({"Threads": 1, "Hash": 16})
        engines.put(engine)

    def balanced(board: chess.Board) -> bool:
        engine = engines.get()
        try:
            # A new game object clears the hash, so the score does not depend
            # on what this worker searched before.
            info = engine.analyse(board, chess.engine.Limit(nodes=NODES),
                                  game=object())
        finally:
            engines.put(engine)
        cp = info["score"].relative.score()        # None for a mate score
        return cp is not None and abs(cp) <= MAX_CP

    kept: list[str] = []
    try:
        with ThreadPoolExecutor(WORKERS) as pool:
            while len(kept) < count:
                batch = [next(source) for _ in range(20 * WORKERS)]
                kept += [" ".join(m.uci() for m in board.move_stack)
                         for board, ok in zip(batch, pool.map(balanced, batch))
                         if ok]
                print(f"{len(kept)}/{count}", flush=True)
    finally:
        while not engines.empty():
            engines.get().quit()

    with open(path, "x") as f:          # in case it appeared meanwhile
        f.writelines(line + "\n" for line in kept[:count])


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument("count", type=int)
    parser.add_argument("seed", type=int, nargs="?", default=SEED)
    args = parser.parse_args()
    make(args.name, args.count, args.seed)


if __name__ == "__main__":
    main()
