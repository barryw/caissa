"""Colossus Chess 4.0 on the fast 6502 simulator, tools/fastcolossus/fastcolossus in `server` mode: a process that
holds a running Colossus. Moves go into its KERNAL keyboard buffer, and its answers are read from the screen at $0400.
core/match/colossus.py plays games with it.
"""
from __future__ import annotations

import subprocess
from pathlib import Path

from vice_colossus import decode_screen_bytes

REPO = Path(__file__).resolve().parents[1]
FASTCOLOSSUS = REPO / "tools" / "fastcolossus" / "fastcolossus"


class FastColossus:
    """Persistent Colossus on the fast core, talking the server line protocol."""

    def __init__(self) -> None:
        self.proc = subprocess.Popen(
            [str(FASTCOLOSSUS), "server"],
            cwd=str(REPO),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            bufsize=1,
        )
        self._expect("READY")

    def _send(self, line: str) -> None:
        assert self.proc.stdin is not None
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def _readline(self) -> str:
        assert self.proc.stdout is not None
        out = self.proc.stdout.readline()
        if not out:
            raise RuntimeError("fastcolossus server closed unexpectedly")
        return out.rstrip("\n")

    def _expect(self, tok: str) -> None:
        line = self._readline()
        if not line.startswith(tok):
            raise RuntimeError(f"expected {tok!r} from server, got {line!r}")

    def poke(self, addr: int, values: list[int]) -> None:
        self._send(f"P {addr:04x} " + " ".join(f"{v:02x}" for v in values))
        self._expect("OK")

    def disable_prediction(self) -> None:
        """$B49B=0 stops Colossus pondering the opponent reply (avoids desync)."""
        self.poke(0xB49B, [0x00])

    def run(self, cycles: int) -> None:
        self._send(f"R {cycles}")
        self._expect("OK")

    def mem(self, addr: int, length: int) -> list[int]:
        self._send(f"M {addr:04x} {length:x}")
        line = self._readline()
        toks = line.split()
        if not toks or toks[0] != "M":
            raise RuntimeError(f"bad M reply: {line!r}")
        return [int(t, 16) for t in toks[1:]]

    def read_screen(self) -> str:
        return decode_screen_bytes(self.mem(0x0400, 1000))

    def inject_move(self, uci: str) -> None:
        """Feed a move as <rank><FILE>RET per square, poking all 6 bytes into the
        KERNAL buffer at once with $C6=6. Fed one key at a time, Colossus takes
        move 1 but silently drops keys from move 2 on, and the move list freezes."""
        m = uci.strip().lower()
        f1, r1, f2, r2 = m[0], m[1], m[2], m[3]
        seq = [ord(r1), ord(f1.upper()), 0x0D, ord(r2), ord(f2.upper()), 0x0D]
        if len(m) >= 5:
            # Promotion: Colossus prompts "Promotion piece?" after the to-square
            # and waits for N/B/R/Q (any other key -> queen). Without this key it
            # never records the move -> the scrape stalls. UCI's 5th char is the
            # piece (q/r/b/n); send it uppercase to answer the prompt.
            seq.append(ord(m[4].upper()))
        self.poke(0x0277, seq)
        self.poke(0x00C6, [len(seq)])

    def close(self) -> None:
        try:
            self._send("Q")
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()
