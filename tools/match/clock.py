#!/usr/bin/env python3
"""A tournament clock for a side that has none of its own, and what both sides had left on it.

    clock.py RESULT.json RULES      e.g. 40/7200+20/3600: 40 moves in 7,200 s, then 20 in 3,600 s again and again

Costs are cycles of a PAL C64, or of the rate that the spec of a side has.

New time is added at each control, and what is left is kept. The moves of the opening count and take no time.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

CPU_HZ = 985_248        # PAL


def rate(spec: str) -> int:
    """The cycles a second of the side with this spec."""
    found = re.search(r":hz:(\d+)$", spec)
    return int(found[1]) if found else CPU_HZ


class OverTime(Exception):
    """The side has lost on time."""


class Clock:
    """The clock of one side, in its own cycles, hz of them a second."""

    def __init__(self, rules: str, played: int, hz: int = CPU_HZ) -> None:
        if not re.fullmatch(r"[1-9]\d*/[1-9]\d*(\+[1-9]\d*/[1-9]\d*)?", rules):
            raise ValueError(f"no clock: {rules!r}, but e.g. 40/7200+20/3600")
        periods = [tuple(map(int, part.split("/"))) for part in rules.split("+")]
        self.first, self.then = periods[0], periods[-1]
        self.hz = hz
        self.to_go, self.left = self.first[0], self.first[1] * hz
        self.at_controls: list[int] = []        # what was left at each, before the new time
        self.played = 0
        for _ in range(played):
            self._count()

    def _count(self) -> bool:
        """One move more. True if it was the last before a control."""
        self.played += 1
        self.to_go -= 1
        if self.to_go:
            return False
        self.to_go = self.then[0]
        self.left += self.then[1] * self.hz
        return True

    def usual(self, wanted: int) -> int:
        """For the next move, that may take twice as much: so there is something left for each that follows, and
        the last before the control, with half of the rest, cannot overstep."""
        return min(wanted, self.left // (self.to_go + 1))

    def charge(self, cycles: int) -> None:
        self.left -= cycles
        if self.left < 0:
            raise OverTime(f"lost on time: move {self.played + 1} is {-self.left} cycles over")
        left = self.left
        if self._count():
            self.at_controls.append(left)


def at_controls(rules: str, played: int, costs: list[int]) -> list[int]:
    """What a side had left at each control that it reached."""
    clock = Clock(rules, played)
    for cost in costs:
        clock.charge(cost)
    return clock.at_controls


def report(result: dict, openings: list[list[str]], rules: str) -> dict:
    """Of both sides, whether they played by this clock or not. least: seconds at a control. A move that the
    match scored as a loss on time was not made, so its cost is not in the result: the forfeit tells of it."""
    said = {}
    for side in "ab":
        hz = result.get(f"{side}_hz") or rate(result.get(side, ""))
        least, controls, over = [], 0, []
        for game in result["games"]:
            white = game["a_white"] == (side == "a")
            opening = len(openings[game["opening"]])
            clock = Clock(rules, (opening + 1) // 2 if white else opening // 2, hz)
            late = game.get("forfeit") == "time" and game["forfeit_by"] == side
            try:
                for cost in game["white_costs" if white else "black_costs"]:
                    clock.charge(cost)
            except OverTime:
                late = True
            if late:
                over.append((game["opening"], "white" if white else "black"))
            least += clock.at_controls
            controls += len(clock.at_controls)
        said[side] = {"controls": controls, "least": round(min(least) / hz, 1) if least else None,
                      "oversteps": len(over), "games_over": over}
    return said


def main() -> None:
    from make_openings import HERE as OPENINGS, load_openings
    result = json.loads(Path(sys.argv[1]).read_text())
    file = OPENINGS / Path(result["openings_file"]).name
    print(json.dumps(report(result, load_openings(file), sys.argv[2]), indent=1))


if __name__ == "__main__":
    main()
