import random
import sys
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "match"))
import colossus  # noqa: E402
from colossus import ColossusGame, parse_moves  # noqa: E402


VALUES = {chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5,
          chess.QUEEN: 9, chess.KING: 0}
SEED = 1  # a seed whose game lasts past move 40


def quiesce(b, alpha, beta):
    if b.is_checkmate():
        return -999
    score = sum(VALUES[p.piece_type] * (1 if p.color == b.turn else -1)
                for p in b.piece_map().values())
    if score >= beta:
        return score
    alpha = max(alpha, score)
    for m in b.generate_legal_captures():
        b.push(m)
        value = -quiesce(b, -beta, -alpha)
        b.pop()
        if value >= beta:
            return value
        alpha = max(alpha, value)
    return alpha


def cautious_move(b, rng):
    """Random move that does not hang material: pure random is mated by move 20."""
    def score(m):
        b.push(m)
        if b.is_checkmate():
            value = 999
        elif b.can_claim_draw() or b.is_game_over():
            value = -500
        else:
            value = -quiesce(b, -999, 999)
        b.pop()
        return value
    moves = list(b.legal_moves)
    rng.shuffle(moves)
    return max(moves, key=score)


@pytest.fixture
def game():
    made = []

    def make(opening):
        made.append(ColossusGame(opening))
        return made[-1]

    yield make
    for g in made:
        g.close()


def test_parses_move_suffixes():
    screen = """  3    e5xf6EP         b8-c6
  7    f6xg7           d6xh2+
  9    c7xb8.N
 40    e1-g1           g7xf8.Q+"""
    assert parse_moves(screen) == {
        5: "e5f6", 6: "b8c6", 13: "f6g7", 14: "d6h2", 17: "c7b8",
        79: "e1g1", 80: "g7f8"}


def test_plays_both_colours(game):
    for opening in (["e2e4", "e7e5", "g1f3", "b8c6"], ["a2a3", "h7h5", "b1c3"]):
        before = chess.Board()
        for u in opening:
            before.push_uci(u)
        g = game(opening)
        mv, cyc = g.reply()
        assert mv in before.legal_moves
        assert g.board.peek() == mv
        assert g.read_board() == g.board.board_fen()
        assert 1_000_000 < cyc < 80_000_000


def test_long_game_stays_in_sync(game):  # 40 full moves against seeded random moves
    rng = random.Random(SEED)
    g = game(["e2e4", "e7e5"])
    while g.board.fullmove_number <= 40:
        g.reply()  # raises if the reply is illegal on our board
        assert g.read_board() == g.board.board_fen()
        assert not g.board.is_game_over(claim_draw=True)
        g.push(cautious_move(g.board, rng).uci())
    g.reply()
    assert g.read_board() == g.board.board_fen()


def test_promotions_agree(game):  # our queen and knight promotions
    for promo, piece in (("q", chess.QUEEN), ("n", chess.KNIGHT)):
        g = game(("e2e4 d7d5 e4e5 f7f5 e5f6 b8c6 g1f3 c8g4 f1b5 d8d6 e1g1 e8c8 "
                  "f6g7 d6h2 f3h2").split())
        g.reply()  # Colossus leaves the g7 pawn free to promote
        move = chess.Move.from_uci("g7f8" + chess.piece_symbol(piece))
        assert move in g.board.legal_moves, g.board.fen()
        g.push(move.uci())
        for _ in range(5):
            g.reply()
            assert g.read_board() == g.board.board_fen()
            g.push(cautious_move(g.board, random.Random(1)).uci())


def test_colossus_promotion_is_read_from_the_board(game):
    for opening in ("a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 b8c6",        # as White
                    "h2h3 a7a5 b2b4 a5b4 a2a3 b4a3 c1b2 a3b2 b1c3"):  # as Black
        g = game(opening.split())
        mv, _ = g.reply()
        assert mv.promotion and g.board.piece_type_at(mv.to_square) == mv.promotion
        assert g.read_board() == g.board.board_fen()


def test_cycles_are_deterministic(game):
    opening = ["d2d4", "d7d5"]
    assert game(opening).reply() == game(opening).reply()


class SettledWithoutEntering:
    """Colossus that stops searching but never lists its move (not reproducible
    on demand with the real program)."""

    def __init__(self):
        self.cycles = 0

    def run(self, cycles):
        self.cycles += cycles

    def read_screen(self):
        positions = min(self.cycles // 1_000_000, 3)
        return f"Positions=00000000{positions}"

    def pondered_move(self, screen):
        return "e2e4"

    def poke(self, addr, values):
        pass


def test_accepts_best_line_and_charges_only_search_time(monkeypatch):
    monkeypatch.setattr(colossus, "FastColossus", SettledWithoutEntering)
    monkeypatch.setattr(SettledWithoutEntering, "disable_prediction",
                        lambda self: None, raising=False)
    g = ColossusGame([])
    g._col.cycles = 0
    mv, cyc = g.reply()
    assert (mv.uci(), cyc) == ("e2e4", 3_000_000)
