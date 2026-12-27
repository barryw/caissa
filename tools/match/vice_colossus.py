"""What Colossus and VICE say, as Python reads it: the text screen of Colossus, a move without its promotion piece, and
the text monitor of VICE (x64sc -remotemonitor).
"""
from __future__ import annotations

import socket
import time
from typing import Any


def sc_to_ascii(b: int) -> str:
    """Decode a single C64 screen code byte to an ASCII char (uppercase fonts)."""
    b &= 0x7F
    if 1 <= b <= 26:
        return chr(ord("a") + b - 1)
    if 0x30 <= b <= 0x39:
        return chr(b)
    if b == 0x20:
        return " "
    if 0x41 <= b <= 0x5A:
        return chr(b - 0x41 + ord("A"))
    table = {
        0x2D: "-",
        0x2B: "+",
        0x2A: "*",
        0x3A: ":",
        0x3D: "=",
        0x28: "(",
        0x29: ")",
        0x2E: ".",
    }
    return table.get(b, ".")


def decode_screen_bytes(data: list[int]) -> str:
    return "\n".join(
        "".join(sc_to_ascii(v) for v in data[r : r + 40]).rstrip()
        for r in range(0, min(len(data), 1000), 40)
    )


def legalize_from_to(board: Any, move4: str, chess_module: Any) -> Any | None:
    """Match a 4-char from/to string to a legal move on the board (queen promo)."""
    from_square = chess_module.parse_square(move4[:2])
    to_square = chess_module.parse_square(move4[2:4])
    matches = [
        move
        for move in board.legal_moves
        if move.from_square == from_square and move.to_square == to_square
    ]
    if not matches:
        return None
    for move in matches:
        if move.promotion == chess_module.QUEEN:
            return move
    return matches[0]


class _Monitor:
    """Persistent connection to a VICE remote text monitor on (host, port).

    A command line halts the CPU and returns the ``(C:$....)`` prompt; ``x``
    resumes. Holding ONE socket open (resume with ``x`` between operations rather
    than reconnecting) is the fix for VICE's monitor-listener wedge under
    connect/close churn.
    """

    def __init__(self, host: str, port: int, connect_timeout: float = 30.0,
                 io_timeout: float = 30.0) -> None:
        self.host, self.port = host, port
        deadline = time.monotonic() + connect_timeout
        attempt = min(5.0, max(1.0, connect_timeout))
        last_exc: OSError | None = None
        while True:
            try:
                self.sock = socket.create_connection((host, port), timeout=attempt)
                break
            except OSError as exc:
                last_exc = exc
                if time.monotonic() >= deadline:
                    raise RuntimeError(
                        f"could not reach VICE monitor at {host}:{port}: {last_exc}")
                time.sleep(0.5)
        self.sock.settimeout(io_timeout)
        self.buf = b""
        self.sock.sendall(b"\n")
        self.wait_prompt()

    def wait_prompt(self, timeout: float = 30.0) -> str:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if b"(C:$" in self.buf and self.buf.rstrip().endswith(b")"):
                out, self.buf = self.buf, b""
                return out.decode("latin1", "replace")
            try:
                chunk = self.sock.recv(65536)
            except socket.timeout:
                break
            if not chunk:
                break
            self.buf += chunk
        out, self.buf = self.buf, b""
        return out.decode("latin1", "replace")

    def cmd(self, line: str, timeout: float = 30.0) -> str:
        self.sock.sendall(line.encode("latin1") + b"\n")
        return self.wait_prompt(timeout)

    def _drain(self, settle: float = 0.15) -> None:
        prev = self.sock.gettimeout()
        try:
            self.sock.settimeout(settle)
            while True:
                try:
                    chunk = self.sock.recv(65536)
                except (socket.timeout, OSError):
                    break
                if not chunk:
                    break
        finally:
            try:
                self.sock.settimeout(prev)
            except OSError:
                pass
        self.buf = b""

    def sync_prompt(self, timeout: float = 10.0) -> None:
        self._drain()
        self.sock.sendall(b"\n")
        out = self.wait_prompt(timeout)
        if "(C:$" not in out:
            raise OSError("VICE monitor prompt not reached (emulator gone?)")

    def resume(self) -> None:
        self.sock.sendall(b"x\n")
        self._drain()

    def close(self) -> None:
        try:
            self.sock.sendall(b"x\n")
            time.sleep(0.05)
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass
