#!/usr/bin/env python3
"""Every generated repertoire entry must be legal and returned exactly."""
import json
import subprocess
from pathlib import Path

import chess

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / "build" / "cref"
DATA = ROOT / "data" / "opening_repertoire.json"

entries = json.loads(DATA.read_text())["entries"]
for i, entry in enumerate(entries):
    board = chess.Board(entry["fen"])
    want = chess.Move.from_uci(entry["best_move_uci"])
    if want not in board.legal_moves:
        raise SystemExit(f"illegal source entry {i}: {want} in {entry['fen']}")
    result = subprocess.run(
        [str(ENGINE), "bestmove", entry["fen"], "1"],
        text=True, capture_output=True, check=True,
    )
    got = result.stdout.split()[1]
    if got != entry["best_move_uci"]:
        raise SystemExit(f"book mismatch {i}: want {entry['best_move_uci']} got {got}")
print(f"opening book: PASS ({len(entries)} verified deterministic entries)")
