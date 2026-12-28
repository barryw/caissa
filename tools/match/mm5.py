"""The Mephisto MM V (Hegener & Glaser, program by Ed Schroeder, 1990) as an engine: mm5:tournament | mm5:SECONDS.

Its program, version 5.1, runs in mm5.c. The ROM is not ours and not in the repository: MM5_ROM names a directory in
which it is looked for by its SHA-1, whatever the file is called. "tournament" is its level 6, 40 moves in 2 hours by its
own clock; SECONDS is one of its levels 1 to 5, a mean and no limit. Its library of openings is off. It cannot be told
not to think on our time, but gets only what the moves on its board take, some 2 seconds a move. Cost is cycles of its
own 65C02, HZ of them a second.
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path

from engines import BUILD, Engine, ModelEngine

SIMULATOR = BUILD / "mm5"
ROM_SHA1 = "77cd6f8eeb03c713249db140d2541e3264328048"       # v5.1
HZ = 4_915_200
LEVELS = {"tournament": "tournament", "5": "1", "10": "2", "20": "3", "60": "4", "120": "5"}


def find_rom() -> Path:
    folder = os.environ.get("MM5_ROM")
    for path in sorted(Path(folder).glob("*")) if folder else []:
        if path.is_file() and path.stat().st_size == 0x8000 and hashlib.sha1(path.read_bytes()).hexdigest() == ROM_SHA1:
            return path
    raise FileNotFoundError(f"the ROM of the Mephisto MM V, 32 KB with SHA-1 {ROM_SHA1}, is not in MM5_ROM={folder or ''}")


class Mm5Engine(ModelEngine):
    void_errors = (RuntimeError, OSError)       # it and the referee disagree, or its simulator died: no loss of its own
    unit = "cycles"
    hz = HZ

    def __init__(self, level: str) -> None:
        if level not in LEVELS:
            raise ValueError(f"no level {level!r}, only {', '.join(LEVELS)}")
        rom = find_rom()
        if not SIMULATOR.is_file():
            raise FileNotFoundError(f"{SIMULATOR} is not there: make build/mm5")
        super().__init__(str(SIMULATOR), 0, {})
        self.level = LEVELS[level]
        self.command = [self.binary, str(rom)]
        self.runner, self.binary = self.binary, str(rom)
        self.settings = (f"v5.1, {'40 moves in 2 hours' if level == 'tournament' else level + ' seconds a move'}, "
                         "no library, no time on ours but for the moves on the board")

    def new_game(self, opening, fen=None):
        if fen:
            raise ValueError("the MM V is only played from the initial position here")
        super().new_game(opening)
        self._expect("ok", self._answer())
        self._expect("ok", self._ask(f"level {self.level}"))
        for uci in opening:
            self._expect("ok", self._ask(f"move {uci}"))

    def push(self, uci, cost=0):
        Engine.push(self, uci, cost)
        self._expect("ok", self._ask(f"move {uci}"))

    def _search(self):
        reply = self._expect("bestmove", self._ask("go"))
        return reply[1], int(reply[3])

    def _ask(self, line):
        self._send(line)
        return self._answer()

    def _expect(self, word: str, reply: list[str]) -> list[str]:
        if reply[:1] != [word]:
            self.proc.kill()                        # out of step: restart next game
            self.proc.wait()
            raise RuntimeError(f"bad reply from the MM V: {reply}")
        return reply
