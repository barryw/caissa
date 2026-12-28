"""Holds the simulator of the Mephisto MM V against MAME. mm5.c plays games against the model and logs them, MAME plays
the logs (mame_mm5.lua), and all that the two displays show has to be the same, at the same cycle but for SLACK. Writes
the games, moves and cycles, for tests/test_mm5.py. Needs MM5_ROM, and in ROMS the set mm5 of MAME.

    python3 tools/match/mame_mm5.py ROMS OPENINGS tests/mm5_games.txt [--mame COMMAND] [--workers N]
"""
from __future__ import annotations

import argparse
import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from engines import BUILD, make_engine

SLACK = 16              # cycles; both read the clock within an instruction, not at the same place of it
LEVELS = ["5"] * 6 + ["tournament"] * 4
MOVES = 40              # of the machine
MODEL = f"model:{BUILD / 'curve/model'}:2000"


def play(level: str, opening: list[str], log: Path) -> str:
    machine, model = make_engine(f"mm5:{level}"), make_engine(MODEL)
    machine.command.append(str(log))
    machine.new_game(opening)
    model.new_game(opening)
    game = [level, *opening]
    try:
        for _ in range(MOVES):
            move, cost = machine.go()
            game.append(f"{move.uci()}/{cost}")
            model.push(move.uci())
            if model.board.is_game_over():
                break
            reply = model.go()[0].uci()
            game.append(reply)
            machine.push(reply)
            if model.board.is_game_over() or model.board.is_repetition(3):
                break
    finally:
        machine.close()
        model.close()
    return " ".join(game)


def shown(path: Path) -> list[tuple[int, str]]:
    lines = [line.split() for line in path.read_text().splitlines()]
    return [(int(line[1]), line[2]) for line in lines if line[0] == "show"]


def compare(ours: list[tuple[int, str]], mames: list[tuple[int, str]]) -> int:
    """The greatest difference in cycles. MAME runs a second longer than the log."""
    if len(ours) < 20 or len(mames) < len(ours):
        raise SystemExit(f"{len(ours)} texts of ours, {len(mames)} of MAME")
    for number, (a, b) in enumerate(zip(ours, mames)):
        if a[1] != b[1] or abs(a[0] - b[0]) > SLACK:
            raise SystemExit(f"text {number}: ours {a}, MAME {b}")
    return max(abs(a[0] - b[0]) for a, b in zip(ours, mames))


def check(number: int, level: str, opening: list[str], roms: str, mame: str) -> str:
    with tempfile.TemporaryDirectory() as folder:
        log, theirs = Path(folder) / "log", Path(folder) / "shown"
        game = play(level, opening, log)
        subprocess.run([mame, "mm5", "-rompath", roms, "-homepath", folder, "-autoboot_delay", "0", "-autoboot_script",
                        str(Path(__file__).with_suffix(".lua")), "-nothrottle", "-video", "none", "-sound", "none",
                        "-skip_gameinfo"], cwd=folder, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       env={**os.environ, "MM5_LOG": str(log), "MM5_SHOWN": str(theirs), "SDL_VIDEODRIVER": "dummy",
                            "SDL_AUDIODRIVER": "dummy"})
        ours = shown(log)
        most = compare(ours, shown(theirs))
    print(f"game {number}, {level}: {len(ours)} texts in {ours[-1][0]} cycles are the same, at most {most} cycles apart",
          flush=True)
    return game


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("roms", type=lambda path: str(Path(path).resolve()))
    p.add_argument("openings", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--mame", default="mame")
    p.add_argument("--workers", type=int, default=4)
    args = p.parse_args()
    openings = [line.split() for line in args.openings.read_text().splitlines() if line and line[0] != "#"]
    # one after the other of White and Black, so that the machine has both
    chosen = [opening[:len(opening) - number % 2] for number, opening in enumerate(openings[:len(LEVELS)])]
    with ThreadPoolExecutor(args.workers) as pool:
        games = list(pool.map(check, range(1, 11), LEVELS, chosen, [args.roms] * 10, [args.mame] * 10))
    args.out.write_text("# Made by tools/match/mame_mm5.py: level, moves, and after / the cycles of those of the machine.\n"
                        + "\n".join(games) + "\n")


if __name__ == "__main__":
    main()
