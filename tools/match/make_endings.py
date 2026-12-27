"""Write a match set of endings: self-play games up to their first fitting position.

    make_endings.py NAME COUNT GAMES.pgn...

The first position of a game after 60 to 180 half-moves with at most 12 men, king and pawns
included, a pawn on the board, and one side ahead by 1 to 4 points (pawn 1, knight and bishop
3, rook 5, queen 9). So one side has something to convert and run_match.py does not end the
game at once. Each line is the whole game so far, as in an opening set. The games come in the
order given; positions are distinct. Only games of our own engines belong here.

endings_selfplay.txt 2000 was made from w4t-3930--base-3930--openings_selfplay-0/games.pgn, a
match of the first net with response tables against the net before, in 2026-12.
"""
import argparse
from pathlib import Path

import chess
import chess.pgn

VALUES = {chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5, chess.QUEEN: 9}


def fits(board: chess.Board) -> bool:
    ahead = sum(v * (len(board.pieces(p, True)) - len(board.pieces(p, False)))
                for p, v in VALUES.items())
    return (60 <= len(board.move_stack) <= 180 and len(board.piece_map()) <= 12
            and 1 <= abs(ahead) <= 4 and bool(board.pawns) and not board.is_check()
            and not board.is_game_over(claim_draw=True))


def endings(paths):
    """The move lists, one at most of each game."""
    seen = set()
    for path in paths:
        with open(path) as f:
            while game := chess.pgn.read_game(f):
                board = game.board()
                for move in game.mainline_moves():
                    board.push(move)
                    if fits(board) and board.epd() not in seen:
                        seen.add(board.epd())
                        yield " ".join(m.uci() for m in board.move_stack)
                        break


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument("count", type=int)
    parser.add_argument("games", type=Path, nargs="+")
    args = parser.parse_args()
    lines = []
    for line in endings(args.games):
        lines.append(line + "\n")
        if len(lines) == args.count:
            break
    else:
        raise SystemExit(f"only {len(lines)} endings")
    with open(Path(__file__).resolve().parent / "openings" / args.name, "x") as f:
        f.writelines(lines)


if __name__ == "__main__":
    main()
