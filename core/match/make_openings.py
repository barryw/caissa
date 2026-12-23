"""Write the match opening sets: seeded random legal play, filtered for balance.

Stockfish only rejects lopsided positions; no book or database is used. Output
depends on the seed, the node budget and the Stockfish version (built with 19),
not on the worker count or timing.
"""
from __future__ import annotations

import random
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from queue import Queue

import chess
import chess.engine

STOCKFISH = "/opt/homebrew/bin/stockfish"
SEED = 20261222
NODES = 200_000
MAX_CP = 60
TUNE, FINAL = 400, 600
WORKERS = 8
HERE = Path(__file__).resolve().parent


def load_openings(path: Path) -> list[list[str]]:
    return [line.split() for line in Path(path).read_text().splitlines()]


def candidates(rng: random.Random):
    """Endless distinct open positions reached by random play."""
    seen = set()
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


def main() -> None:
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
    source = candidates(random.Random(SEED))
    try:
        with ThreadPoolExecutor(WORKERS) as pool:
            while len(kept) < TUNE + FINAL:
                batch = [next(source) for _ in range(20 * WORKERS)]
                kept += [" ".join(m.uci() for m in board.move_stack)
                         for board, ok in zip(batch, pool.map(balanced, batch))
                         if ok]
                print(f"{len(kept)}/{TUNE + FINAL}", flush=True)
    finally:
        while not engines.empty():
            engines.get().quit()

    for name, lines in (("openings_tune.txt", kept[:TUNE]),
                        ("openings_final.txt", kept[TUNE:TUNE + FINAL])):
        (HERE / name).write_text("".join(line + "\n" for line in lines))


if __name__ == "__main__":
    main()
