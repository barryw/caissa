"""Engines the match runner can pit against each other.

Specs: colossus | colossus:long | colossus:strongest | colossus:strongest-unpredicting | old:NODES | oldfull:DEPTH |
model:BINARY:NODES[:option=value,...] | asm:IMAGE:CYCLES[:uneven:SHARE[:clock:MOVES/SECONDS+MOVES/SECONDS]] | stockfish:ELO[:SECONDS+INCREMENT] |
stockfish:skillLEVEL[:SECONDS+INCREMENT] | quirkafleeg:15 | quirkafleeg:tournament | leo:15 | leo:tournament |
chessxl:SECONDS[:reu], a level by the seconds that it names
"""
from __future__ import annotations

import os
import subprocess
import tempfile
import threading
import time
from pathlib import Path

import chess

from c64program import ProgramFault, x64sc
from chessxl import LEVELS as CHESSXL_LEVELS
from chessxl import MAX_PLIES as CHESSXL_PLIES
from chessxl import PRG as CHESSXL_PRG
from chessxl import REU_PRG as CHESSXL_REU_PRG
from chessxl import ChessXLGame, ChessXLReuGame
from chessxl import require_files as require_chessxl
from chessxl import require_reu_files as require_chessxl_reu
from clock import Clock
from colossus import KEYCOLOSSUS, ColossusGame, ColossusStall, require_files
from leo import LEVELS as LEO_LEVELS
from leo import PRG as LEO_PRG
from leo import LeoGame
from leo import require_files as require_leo
from make_openings import STOCKFISH
from match_fast import FASTCOLOSSUS     # colossus.py puts its folder on the path
from quirkafleeg import LEVELS, PRG, QuirkafleegGame
from quirkafleeg import require_files as require_quirkafleeg

CORE = Path(__file__).resolve().parents[1]
SRC = CORE.parent / "src"
BUILD = CORE / "build"
OLD_DEPTH = 6           # no effect: cref searches to depth 64 when given a node budget
MAX_PLIES = 300         # a longer game is a draw
MOVE_TIMEOUT = 600      # seconds; a hung engine counts as crashed
# $B468..$B46F time control for colossus:long. The default level has 10 in
# $B469/$B46E (about 14M cycles a move); 45 gives a median of about 54M.
# These are the bytes its menu writes for 45 s. Matches up to 2026-12-24 (core/build/task11) were
# played without $B46B to $B46D, so with 10 s a move after move 60: see RESULTS.md, 2026-12-25.
LONG_POKES = ((0xB468, 0), (0xB469, 45), (0xB46A, 0), (0xB46B, 0), (0xB46C, 45), (0xB46D, 0),
              (0xB46E, 45), (0xB46F, 0))

# What its menu writes for 180 s a move, its book on, thinking on our time: test_colossus.py.
# Seconds, minutes and hours for the first 60 moves, for the next 60, then minutes and hours.
STRONGEST_POKES = ((0xB407, 1), (0xB49B, 1),
                   (0xB468, 0), (0xB469, 0), (0xB46A, 3), (0xB46B, 0), (0xB46C, 0), (0xB46D, 3),
                   (0xB46E, 0), (0xB46F, 3))


class Engine:
    """One side of a game. go() plays a move on self.board; push() is the
    opponent's. Subclasses implement _search() -> (uci, cost)."""

    void_errors: tuple[type[Exception], ...] = ()  # voids the game, no loss
    unit = "nodes"
    timeout = MOVE_TIMEOUT
    max_plies = MAX_PLIES
    binary: str | Path | None = None    # the file that plays, if it is one
    runner: str | Path | None = None    # the program that runs it and counts, if that is another
    predicts = False    # thinks on the opponent's time: has to be told how long that was
    answers: list[str] = []     # what it said to each go of this game, if that is worth keeping
    settings = ""       # for the PGN, if the spec does not say it all

    def new_game(self, opening: list[str], fen: str | None = None) -> None:
        self.fen = fen
        self.board = chess.Board(fen) if fen else chess.Board()
        for uci in opening:
            self.board.push_uci(uci)

    def go(self) -> tuple[chess.Move, int]:
        uci, cost = self._search()
        move = chess.Move.from_uci(uci)
        if move in self.board.legal_moves:      # the runner scores illegal ones
            self.board.push(move)
        return move, cost

    def push(self, uci: str, cost: int = 0) -> None:
        self.board.push_uci(uci)

    def end(self, uci: str) -> None:
        """The opponent's move that ended the game."""

    def counters(self) -> dict[str, int]:
        return {}

    def close(self) -> None:
        pass


class ColossusEngine(Engine):
    """Cost is emulated 6502 cycles."""

    void_errors = (ColossusStall, RuntimeError, OSError)
    unit = "cycles"
    runner = FASTCOLOSSUS

    def __init__(self, pokes: tuple[tuple[int, int], ...] = (), keys: bool = False,
                 seconds: int = 10) -> None:
        require_files(keys)     # before play: a match cannot go on without them
        self.pokes, self.keys, self.seconds = pokes, keys, seconds
        self.predicts = dict(pokes).get(0xB49B) == 1
        if keys:
            self.runner = KEYCOLOSSUS
        self.game = None
        self._done = {"retypes": 0, "best_line": 0}

    def new_game(self, opening, fen=None):
        if fen:
            raise ValueError("Colossus can only start from the initial position")
        self.close()
        self.game = ColossusGame(opening, pokes=self.pokes, keys=self.keys,
                                 seconds=self.seconds)

    @property
    def board(self):
        return self.game.board

    @property
    def answers(self):
        return self.game.log if self.game else []

    def go(self):
        return self.game.reply()

    def push(self, uci, cost=0):
        self.game.push(uci, cost)

    def counters(self):
        return {k: n + (getattr(self.game, k) if self.game else 0)
                for k, n in self._done.items()}

    def close(self):
        if self.game:
            self._done = self.counters()
            self.game.close()
            self.game = None


class ProgramEngine(Engine):
    """A released C64 program in VICE. Cost is cycles, see quirkafleeg.py, leo.py and chessxl.py; a new VICE for each game."""

    void_errors = (ProgramFault, OSError)
    unit = "cycles"

    def __init__(self, name: str, level: str) -> None:
        # Looked up here, not in a table of the module: the tests replace them.
        programs = {
            "quirkafleeg": (LEVELS, require_quirkafleeg, PRG, QuirkafleegGame, "Quirkafleeg C64 1.4.0", ", screen off"),
            "leo": (LEO_LEVELS, require_leo, LEO_PRG, LeoGame, "CalcSim Chess C64 2026.9, LEO VIII.1 NN8", ""),
            "chessxl": (CHESSXL_LEVELS, require_chessxl, CHESSXL_PRG, ChessXLGame, "Chess XL C64 1.1.2, no REU, network",
                        ", screen off"),
            "chessxl:reu": (CHESSXL_LEVELS, require_chessxl_reu, CHESSXL_REU_PRG, ChessXLReuGame,
                            "Chess XL C64 1.1.2, 16 MB REU with its book and endgame tables, network", ", screen off"),
        }
        level, colon, form = level.partition(":")
        if name + colon + form not in programs:
            raise ValueError(f"no such form of {name}: {form}")
        levels, require, self.binary, self.play, title, more = programs[name + colon + form]
        if level not in levels:
            raise ValueError(f"no such level of {name}: {level}")
        require()
        self.level, self.runner = level, x64sc()
        if name == "chessxl":
            self.max_plies = CHESSXL_PLIES
        book = "its book, which cannot be switched off" if name == "chessxl" else "book off"
        sound = "" if name == "chessxl" else ", sound off"
        self.settings = f"{title}, {levels[level][0]}, {book}, pondering off{more}{sound}"
        self.game, self._retypes = None, 0

    def new_game(self, opening, fen=None):
        if fen:
            raise ValueError("a C64 program can only start from the initial position")
        self.close()
        self.game = self.play(opening, self.level)

    @property
    def board(self):
        return self.game.board

    @property
    def answers(self):
        return self.game.log if self.game else []

    def go(self):
        return self.game.reply()

    def push(self, uci, cost=0):
        self.game.push(uci)

    def end(self, uci):
        self.game.end(uci)

    def counters(self):
        return {"retypes": self._retypes + (self.game.retypes if self.game else 0)}

    def close(self):
        if self.game:
            self._retypes = self.counters()["retypes"]
            self.game.close()
            self.game = None


def build_old(selective: bool) -> Path:
    """Old Caissa as its C64 build behaves, compiled into core/build/."""
    name = "selective" if selective else "fullwidth"
    out = BUILD / f"old_{name}"
    sources = [SRC / f for f in ("board.c", "movegen.c", "eval.c",
                                 f"search_{name}.c", "egtb.c")]
    wrapper = CORE / "match" / "old_nobook.c"           # includes cref.c
    sources.append(wrapper)
    inputs = sources + list(SRC.glob("*.h")) + list(SRC.glob("*.inc"))
    inputs.append(CORE.parent / "apps" / "cli" / "cref.c")
    if out.exists() and out.stat().st_mtime >= max(p.stat().st_mtime for p in inputs):
        return out
    BUILD.mkdir(exist_ok=True)
    flags = ["-DCREF_SEARCH_SELECTIVE=1"] if selective else []
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:  # workers may race
        binary = Path(tmp) / out.name
        subprocess.run(["cc", "-O3", "-w", "-D__mos__", *flags, f"-I{SRC}",
                        *map(str, sources), "-o", str(binary), "-lm"], check=True)
        os.replace(binary, out)
    return out


class OldEngine(Engine):
    """The shipped Caissa with its book off. It is given a FEN only, so no game
    history: it cannot see repetitions. Cost is nodes + quiescence nodes, what
    CAISSA_NODE_BUDGET charges."""

    def __init__(self, selective: bool, depth: int, nodes: int = 0) -> None:
        self.binary = build_old(selective)
        self.depth = depth
        self.env = {k: v for k, v in os.environ.items() if k != "CAISSA_NODE_BUDGET"}
        if nodes:
            self.env["CAISSA_NODE_BUDGET"] = str(nodes)

    def _search(self):
        out = subprocess.run(
            [str(self.binary), "bestmove", self.board.fen(), str(self.depth)],
            env=self.env, capture_output=True, text=True, check=True,
            timeout=MOVE_TIMEOUT).stdout.split()
        return out[1], sum(int(out[out.index(k) + 1]) for k in ("nodes", "qnodes"))


class ModelEngine(Engine):
    """A long-lived process speaking the model line protocol."""

    def __init__(self, binary: str, nodes: int, options: dict[str, str]) -> None:
        if not os.access(binary, os.X_OK):
            raise ValueError(f"not an executable: {binary}")
        self.binary = binary
        self.depth = options.pop("depth", None)   # part of "go", not an option
        self.limit = f"nodes {nodes}" + (f" depth {self.depth}" if self.depth else "")
        self.options, self.command = options, [binary]
        self.proc = None

    def _send(self, line: str) -> None:
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def new_game(self, opening, fen=None):
        super().new_game(opening, fen)
        if self.proc is None or self.proc.poll() is not None:
            self.close()                        # reap a dead one
            self.proc = subprocess.Popen(self.command, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, text=True)
            for name, value in self.options.items():
                self._send(f"option {name} {value}")
        self._send("new")

    def _position(self):
        start = f"fen {self.fen}" if self.fen else "startpos"
        moves = " ".join(m.uci() for m in self.board.move_stack)
        self._send(f"position {start}" + (f" moves {moves}" if moves else ""))

    def _search(self):
        self._position()
        self._send(f"go {self.limit}")
        timer = threading.Timer(self.timeout, self.proc.kill)
        timer.start()
        try:
            reply = self.proc.stdout.readline().split()
        finally:
            timer.cancel()
        if len(reply) < 2 or reply[0] != "move":
            self.proc.kill()                      # out of step: restart next game
            self.proc.wait()
            raise RuntimeError(f"bad reply from {self.binary}: {reply}")
        self._answered(reply)
        return reply[1], int(reply[reply.index(self.unit) + 1])

    def _answered(self, reply):
        pass

    def close(self):
        if self.proc:
            try:                                # tolerates a dead process
                self.proc.communicate("quit\n", timeout=5)
            except (subprocess.TimeoutExpired, BrokenPipeError):
                self.proc.kill()
                self.proc.wait()
                self.proc.stdout.close()
            self.proc = None


class AsmEngine(ModelEngine):
    """The 6502 core: IMAGE.bin and IMAGE.sym, run by the core_sim beside them. CYCLES is all
    that a move may take, see core_sim.c; core_sim ends with an error at one that takes
    more, which is a crash. The opening is set up and not counted, as for Colossus.

    With SHARE a move takes SHARE * CYCLES as a rule, less when nothing changes and up to twice
    that in trouble: says_stop in core_sim.c. SHARE is to be set so that the mean is CYCLES.

    With a clock too, e.g. 40/7200+20/3600, see clock.py, it is less when time is short, so that no move can
    overstep. If one did, that is a loss on time."""

    unit = "cycles"

    def __init__(self, image: str, cycles: int, share: float | None = None, rules: str | None = None) -> None:
        if share is not None and not share > 0:
            raise ValueError(f"no share of the time: {share}")
        super().__init__(str(Path(image).with_name("core_sim")), 0, {})
        self.command = [self.binary, image]
        self.runner = self.binary
        self.binary = image + ".bin"
        self.limit = f"cycles {cycles}" if share is None else f"uneven {round(cycles * share)}"
        self.timeout = max(MOVE_TIMEOUT, cycles // 100_000)
        self.rules, self.clock = rules, None
        if rules is not None:
            Clock(rules, 0)                     # a bad one stops the match before play
            self.wanted = round(cycles * share)
            self.settings = f"clock {rules}, usual time {self.wanted} cycles"

    def new_game(self, opening, fen=None):
        super().new_game(opening, fen)
        self.answers, self.clock = [], None
        self._position()

    def _search(self):
        if self.rules is None:
            return super()._search()
        if self.clock is None:                  # the side to move is ours, with as many moves in the opening
            self.clock = Clock(self.rules, len(self.board.move_stack) // 2)
        usual = self.clock.usual(self.wanted)
        self.limit = f"uneven {usual}"
        move, cost = super()._search()
        self.clock.charge(cost)
        self.answers[-1] += f" usual {usual} left {self.clock.left}"
        return move, cost

    def _answered(self, reply):
        self.answers.append(" ".join(reply))


class StockfishEngine(ModelEngine):
    """Stockfish at a set UCI_Elo, or at a whole "Skill Level" from 0 to 19 (skillLEVEL), on a clock
    of its own. Cost is wall-clock ms.

    It picks its weaker move once depth 1 + int(level) is done, 4 to 7 plies at 1800 to 2400 and
    a matter of milliseconds; the rest of its time only fills its hash table. The answers have its
    depth and nodes, to show how much a busy machine takes of that. When it is late on its clock,
    as it is by some ms on a busy machine, that is logged and no loss: the clock is there to give
    it the time its Elo was calibrated at."""

    unit = "ms"

    def __init__(self, strength: str, seconds: float = 120, increment: float = 1) -> None:
        by_level = strength.startswith("skill")
        number = int(strength.removeprefix("skill"))
        lowest, highest = (0, 19) if by_level else (1320, 3190)
        if not lowest <= number <= highest:
            raise ValueError(f"{strength} is not from {lowest} to {highest}")
        if not seconds > 0:
            raise ValueError("no time on the clock")
        super().__init__(STOCKFISH, 0, {"Threads": "1", "Hash": "16",
                                        "UCI_LimitStrength": "false" if by_level else "true",
                                        "Skill Level" if by_level else "UCI_Elo": str(number)})
        self.seconds, self.increment = seconds, increment

    def _until(self, word: str) -> tuple[str, str]:
        """The line that begins with word, and the last one before it that tells nodes."""
        last = "info depth 0 nodes 0"
        timer = threading.Timer(self.timeout, self.proc.kill)
        timer.start()
        try:
            while line := self.proc.stdout.readline():
                if line.split()[:1] == [word]:
                    return line, last
                if " nodes " in line:           # not so: info depth 9 currmove g1f3
                    last = line
        finally:
            timer.cancel()
        self.proc.kill()                        # restart next game
        self.proc.wait()
        raise RuntimeError(f"no {word} from {self.binary}")

    def new_game(self, opening, fen=None):
        Engine.new_game(self, opening, fen)
        if self.proc is None or self.proc.poll() is not None:
            self.close()                        # reap a dead one
            self.proc = subprocess.Popen(self.command, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, text=True)
            name = self._until("Stockfish")[0].split(" by ")[0].strip()     # its greeting
            self._send("uci")
            self._until("uciok")
            for option in self.options.items():
                self._send("setoption name {} value {}".format(*option))
            self.settings = (f"{name}, {', '.join(map(' '.join, self.options.items()))}, no book, "
                             f"{self.seconds:g} s + {self.increment:g} s a game")
        self._send("ucinewgame")
        self._send("isready")
        self._until("readyok")
        self.clock, self.answers = self.seconds, []

    def _search(self):
        self._position()
        clock, increment = round(self.clock * 1000), round(self.increment * 1000)
        started = time.perf_counter()
        self._send(f"go wtime {clock} btime {clock} winc {increment} binc {increment}")
        reply, info = (line.split() for line in self._until("bestmove"))
        spent = time.perf_counter() - started
        late = max(0, spent - self.clock)
        self.clock = max(0, self.clock - spent) + self.increment
        ms = round(spent * 1000)
        depth, nodes = (info[info.index(word) + 1] for word in ("depth", "nodes"))
        self.answers.append(f"move {reply[1]} ms {ms} depth {depth} nodes {nodes}"
                            + (f" late {late * 1000:.0f}" if late else ""))
        return reply[1], ms


def make_engine(spec: str) -> Engine:
    kind, _, rest = spec.partition(":")
    if spec == "colossus":
        return ColossusEngine()
    if spec == "colossus:long":
        return ColossusEngine(LONG_POKES, seconds=45)
    if spec in ("colossus:strongest", "colossus:strongest-unpredicting"):
        pokes = {**dict(STRONGEST_POKES), 0xB49B: int(spec == "colossus:strongest")}
        return ColossusEngine(tuple(pokes.items()), keys=True, seconds=180)
    if kind == "old":
        return OldEngine(True, OLD_DEPTH, nodes=int(rest))
    if kind == "oldfull":
        return OldEngine(False, int(rest))
    if kind == "model":
        binary, nodes, *options = rest.split(":")
        pairs = options[0].split(",") if options else []
        return ModelEngine(binary, int(nodes), dict(p.split("=", 1) for p in pairs))
    if kind == "asm":
        even, uneven, share = rest.partition(":uneven:")
        share, clock, rules = share.partition(":clock:")
        image, cycles = even.rsplit(":", 1)
        return AsmEngine(image, int(cycles), float(share) if uneven else None, rules if clock else None)
    if kind == "stockfish":
        strength, _, control = rest.partition(":")
        seconds, increment = control.split("+") if control else (120, 1)
        return StockfishEngine(strength, float(seconds), float(increment))
    if kind in ("quirkafleeg", "leo", "chessxl"):
        return ProgramEngine(kind, rest)
    raise ValueError(f"unknown engine spec {spec!r}")
