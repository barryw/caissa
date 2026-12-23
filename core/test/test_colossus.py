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


def quiesce(b, alpha, beta, depth=4):  # capped: some lines take minutes
    if b.is_checkmate():
        return -999
    score = sum(VALUES[p.piece_type] * (1 if p.color == b.turn else -1)
                for p in b.piece_map().values())
    if score >= beta:
        return score
    alpha = max(alpha, score)
    if depth == 0:
        return alpha
    for m in b.generate_legal_captures():
        b.push(m)
        value = -quiesce(b, -beta, -alpha, depth - 1)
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


def test_missing_files_are_all_named(tmp_path, monkeypatch):
    monkeypatch.setattr(colossus, "REPO", tmp_path)
    runtime = tmp_path / "build/colossus_extract/runtime"
    files = [tmp_path / "tools/fastcolossus/fastcolossus", runtime / "ready.ram.bin",
             runtime / "ready_cpu.ram.bin"]
    with pytest.raises(colossus.ColossusMissing) as e:
        ColossusGame([])
    assert all(str(f) in str(e.value) for f in files)
    for f in files:
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(bytes(0x10000))
    colossus.require_files()
    files[2].write_bytes(bytes(100))                        # cut short
    with pytest.raises(colossus.ColossusMissing) as e:
        colossus.require_files()
    assert [str(f) in str(e.value) for f in files] == [False, False, True]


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


@pytest.mark.parametrize("opening, moves, seed", [
    (["e2e4", "e7e5"], 40, 29),   # Colossus is White
    (["e2e4"], 32, 1),           # Colossus is Black
])
def test_long_game_stays_in_sync(game, opening, moves, seed):  # against seeded random moves
    rng = random.Random(seed)
    g = game(opening)
    while g.board.fullmove_number <= moves:
        g.reply()  # raises if the reply is illegal on our board
        assert g.read_board() == g.board.board_fen()
        assert not g.board.is_game_over(claim_draw=True)
        g.push(cautious_move(g.board, rng).uci())
    g.reply()
    assert g.read_board() == g.board.board_fen()


@pytest.mark.parametrize("opening, ours", [([], "e2e4"), (["e2e4"], "c7c5")])
def test_our_side_moves_first(game, opening, ours):
    g = game(opening)
    for _ in range(3):
        g.push(ours)
        before = g.board.copy()
        mv, cyc = g.reply()
        assert mv in before.legal_moves and g.board.peek() == mv
        assert g.read_board() == g.board.board_fen()
        assert 1_000_000 < cyc < 200_000_000
        ours = cautious_move(g.board, random.Random(1)).uci()
    assert g.retypes == 0      # Colossus drops nothing here: it is only slow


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

    def disable_prediction(self):
        pass


def test_accepts_best_line_and_charges_only_search_time(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda: None)
    monkeypatch.setattr(colossus, "FastColossus", SettledWithoutEntering)
    g = ColossusGame([])
    g._col.cycles = 0
    mv, cyc = g.reply()
    assert (mv.uci(), cyc) == ("e2e4", 3_000_000)
    assert g.best_line == 1


class ListsDifferentMove(SettledWithoutEntering):
    """Takes e2e4 from the best line, then the list shows d2d4 was played."""

    typed = False

    def inject_move(self, uci):
        self.typed = True

    def read_screen(self):
        if self.typed:
            return "  1    d2-d4           e7-e5"
        return super().read_screen()


def test_best_line_reply_contradicted_by_the_list_is_a_stall(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda: None)
    monkeypatch.setattr(colossus, "FastColossus", ListsDifferentMove)
    g = ColossusGame([])
    g.reply()
    g.push("e7e5")
    with pytest.raises(colossus.ColossusStall, match="best line said e2e4"):
        g.reply()


class DropsFirstTyping(SettledWithoutEntering):
    injected = 0

    def inject_move(self, uci):
        self.injected += 1

    def mem(self, addr, length):
        return [0] * length

    def read_screen(self):
        if self.injected >= 2:
            return "  1    e2-e4           e7-e5\n  2    g1-f3"
        return "  1    e2-e4"


def test_retyping_is_counted_and_not_charged_to_colossus(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda: None)
    monkeypatch.setattr(colossus, "FastColossus", DropsFirstTyping)
    g = ColossusGame([])
    g.reply()
    g.push("e7e5")
    mv, cyc = g.reply()
    assert (mv.uci(), cyc, g.retypes) == ("g1f3", colossus.CHUNK, 1)
