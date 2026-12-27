import random
import sys
from pathlib import Path

import chess
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "match"))
import colossus  # noqa: E402
import dump_colossus_runtime  # noqa: E402
import engines  # noqa: E402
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

    def make(opening, **settings):
        made.append(ColossusGame(opening, **settings))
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


def test_a_knight_is_typed_on_the_matrix(game):
    """Colossus takes every key that is not N, B or R for a queen. The matrix is that of the C64."""
    g = game(("e2e4 d7d5 e4e5 f7f5 e5f6 b8c6 g1f3 c8g4 f1b5 d8d6 e1g1 e8c8 "
              "f6g7 d6h2 f3h2 a7a6 g7f8n").split(), pokes=quick(), keys=True)
    assert g.read_board() == g.board.board_fen()
    c64 = ["\x14\r......", "3WA4ZSE.", "5RD6CFTX", "7YG8BHUV", "9IJ0MKON", "+PL-.:@,", "#*;.. =/",
           "1..2 .Q."]
    typed = {key: (c, r) for c, rows in enumerate(g._col.MATRIX) for r, key in enumerate(rows) if key != "."}
    assert set(typed) == set("\x14\r12345678ABCDEFGHNQR")
    assert all(c64[c][r] == key for key, (c, r) in typed.items())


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

    line = "Best line(Score:Mtrl 0 Psnl 0)\ne2e4 e7e5 g1f3"

    def __init__(self):
        self.cycles = 0

    def run(self, cycles):
        self.cycles += cycles

    def read_screen(self):
        positions = min(self.cycles // 1_000_000, 3)
        return f"Positions=00000000{positions}\n{self.line}"

    def poke(self, addr, values):
        pass

    def disable_prediction(self):
        pass


def test_accepts_best_line_and_charges_only_search_time(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda *_: None)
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
    monkeypatch.setattr(colossus, "require_files", lambda *_: None)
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
    monkeypatch.setattr(colossus, "require_files", lambda *_: None)
    monkeypatch.setattr(colossus, "FastColossus", DropsFirstTyping)
    g = ColossusGame([])
    g.reply()
    g.push("e7e5")
    mv, cyc = g.reply()
    assert (mv.uci(), cyc, g.retypes) == ("g1f3", colossus.CHUNK, 1)


# ---- at its strongest: 180 s a move, its book, thinking on our time ----

STRONGEST = engines.STRONGEST_POKES


def test_the_menu_writes_what_strongest_and_long_poke(game):
    """Shift-T, Return for average mode, then minutes and seconds; Shift-Q shows book and prediction."""
    g = game([], pokes=((0xB407, 1), (0xB49B, 1)))
    down, up, enter = 0x11, 0x91, 0x0D

    def press(*codes):
        for code in codes:
            g._col.poke(0x0277, [code])
            g._col.poke(0x00C6, [1])
            g._col.run(1_000_000)

    press(0xD4, enter, enter, *[up] * 35, enter)        # from 0:10 to 0:45
    assert {a: g._col.mem(a, 1)[0] for a, _ in engines.LONG_POKES} == dict(engines.LONG_POKES)
    assert {a for a, _ in engines.LONG_POKES} == set(range(0xB468, 0xB470))
    press(0xD4, enter, up, up, up, enter, *[down] * 45, enter)
    assert {a: g._col.mem(a, 1)[0] for a, _ in STRONGEST} == dict(STRONGEST)
    press(0xD1, up, enter)
    assert (g._col.mem(0xB407, 1), g._col.mem(0xB49B, 1)) == ([0], [1])
    press(up, enter)
    assert (g._col.mem(0xB407, 1), g._col.mem(0xB49B, 1)) == ([0], [0])


def quick(book=0, prediction=1):
    """Two seconds a move in place of 180: the same way through Colossus and the driver, but cheap."""
    time = {0xB469: 2, 0xB46A: 0, 0xB46C: 2, 0xB46D: 0, 0xB46E: 2, 0xB46F: 0}
    return tuple({**dict(STRONGEST), **time, 0xB407: book, 0xB49B: prediction}.items())


OWN = "e2e4 e7e5 g1f3 d7d6 a2a3 h7h6".split()


def test_it_thinks_on_our_time_and_a_right_guess_is_used(game):
    """Colossus White. The same reply of ours, guessed and not guessed (prediction off)."""
    logs = []
    for prediction in (1, 0):
        g = game(OWN, pokes=quick(prediction=prediction), keys=True)
        g.reply()
        guess = g.assumed()
        if prediction:
            ours = guess
        g.push(ours, 30_000_000)
        g.reply()       # compares the boards itself
        assert g.retypes == 0
        logs.append(dict(zip(g.log[-1].split()[::2], g.log[-1].split()[1::2])))
    assert [x["assumed"] for x in logs] == [ours, "-"]
    assert int(logs[0]["cycles"]) < int(logs[1]["cycles"])
    assert 0 < int(logs[1]["entry"]) < int(logs[1]["cycles"])
    assert int(logs[0]["positions"]) > int(logs[1]["positions"])


def test_strongest_runs_for_as_long_as_our_move_took(monkeypatch):
    """At 2 s a move SETTLE_CYCLES alone are enough for all its thinking, so the cycles are counted."""
    class FirstKey(Exception):
        pass

    def press(*_, **more):
        raise FirstKey
    engine = engines.make_engine("colossus:strongest")
    try:
        engine.new_game(["e2e4", "e7e5"])
        engine.go()                                     # from its book
        col, ran = engine.game._col, []
        run = col.run
        monkeypatch.setattr(col, "run", lambda cycles: (ran.append(cycles), run(cycles)))
        monkeypatch.setattr(col, "press", press)
        engine.push("a7a6", 30_000_000)
        with pytest.raises(FirstKey):
            engine.go()
        assert sum(ran) == 30_000_000 - colossus.SETTLE_CYCLES == 20_000_000
    finally:
        engine.close()


def test_the_log_has_the_cycles_it_really_had(game):
    """None before its first move; never less than SETTLE_CYCLES later, however fast we were."""
    g = game(["e2e4"], pokes=quick(), keys=True)
    g.reply()
    g.push("g1f3", 1_000)
    g.reply()
    late = game([], pokes=quick(), keys=True)
    late.push("e2e4", 30_000_000)
    late.reply()
    assert [x.split()[-1] for x in g.log + late.log] == ["0", "10000000", "0"]


def test_a_best_line_is_no_reply_when_the_boards_are_compared(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda *_: None)
    monkeypatch.setattr(colossus, "KeyedColossus", SettledWithoutEntering)
    g = ColossusGame([], keys=True)
    with pytest.raises(colossus.ColossusStall, match="stands still.*e2e4"):
        g.reply()
    assert not g.board.move_stack and g.best_line == 0


def test_a_wrong_guess_as_black_keeps_the_boards_together(game):
    g = game(["a2a3", "h7h5", "b1c3"], pokes=quick(), keys=True)
    g.reply()
    guess = g.assumed()
    ours = next(m.uci() for m in g.board.legal_moves if m.uci() != guess)
    g.push(ours, 15_000_000)
    g.reply()
    assert g.read_board() == g.board.board_fen()
    assert guess and f"assumed {guess} think 15000000" in g.log[-1]


def test_its_book_answers_at_once_from_the_first_move(game):
    """As White from the initial position it turns the board round, which reply() must allow for."""
    white, black = (game(o, pokes=STRONGEST, keys=True, seconds=180) for o in ([], ["e2e4"]))
    white.reply()
    white.push("d7d5" if white.board.peek().uci() == "e2e4" else "g8f6", 12_000_000)
    for g in (white, black):
        g.reply()
        assert int(g.log[-1].split()[3]) < 10_000_000 and int(g.log[-1].split()[7]) < 100, g.log


def test_a_key_lost_while_it_thinks_is_typed_again(game, monkeypatch):
    g = game(OWN, pokes=quick(), keys=True)
    g.reply()
    press, count = g._col.press, []

    def loses_the_fifth(key, *args, **more):
        count.append(key)
        if len(count) != 5:
            press(key, *args, **more)
    monkeypatch.setattr(g._col, "press", loses_the_fifth)
    g.push("b8c6", 12_000_000)
    g.reply()
    assert g.retypes == 1 and g.read_board() == g.board.board_fen()


def test_keys_are_held_until_it_looks(game):
    """It sees a mate, has nothing left to think about, and looks at the keyboard 24 times less often."""
    g = game("e2e3 h7h5 e1e2 c7c5 b1a3 g7g6 b2b3 b8a6 d2d4 c5d4 d1d4 g8f6 g1f3 f8g7 c2c4 e8g8".split(), pokes=quick(), keys=True)
    assert g.reply()[0].uci() == "c1b2"
    g.push("a6b4", 12_000_000)
    assert "Lookahead=12" in g._col.read_screen()
    g.reply()
    assert g.retypes == 0


def test_another_board_inside_colossus_is_a_stall(game, monkeypatch):
    g = game(OWN, pokes=quick(), keys=True)
    monkeypatch.setattr(g, "read_board", lambda: chess.STARTING_BOARD_FEN)
    with pytest.raises(colossus.ColossusStall, match="Colossus's board"):
        g.reply()


def test_a_setting_that_is_not_in_force_is_a_stall(game):
    with pytest.raises(colossus.ColossusStall, match=r"B46A is 0, not 3"):
        class Deaf(colossus.KeyedColossus):
            def poke(self, addr, values):
                if addr != 0xB46A:
                    super().poke(addr, values)
        with pytest.MonkeyPatch.context() as m:
            m.setattr(colossus, "KeyedColossus", Deaf)
            game([], pokes=STRONGEST, keys=True)


def test_the_stall_limits_grow_with_the_level(monkeypatch):
    monkeypatch.setattr(colossus, "require_files", lambda *_: None)
    monkeypatch.setattr(colossus, "FastColossus", SettledWithoutEntering)
    normal, long, strongest = (ColossusGame([], seconds=s) for s in (10, 45, 180))
    assert (normal.budget, normal.static) == (colossus.BUDGET_CYCLES, colossus.STATIC_CYCLES)
    assert long.budget > 2_000_000_000      # 680M were seen
    assert strongest.budget >= 4_000_000_000
    assert strongest.static == 18 * colossus.STATIC_CYCLES
    monkeypatch.setattr(SettledWithoutEntering, "line", "")
    with pytest.raises(colossus.ColossusStall, match="no reply"):
        normal.reply()
    assert normal._col.cycles < colossus.BUDGET_CYCLES + 20_000_000


def test_the_dump_is_of_the_board_and_vice_gets_whole_names(tmp_path, monkeypatch):
    """The lines of LOAD and the title name Colossus too. VICE has a directory of its own, and the
    place of the program differs between disk images."""
    asked, memory = [], bytearray(b" " * 0x10000)
    shown = [b"LOAD COLOSSUS 4.0-D FILE NOT FOUND", b"COLOSSUS 4.0  LOADING", b"* COLOSSUS 4.0 *",
             b"* COLOSSUS 4.0 *  WHITE  BLACK  OPPONENT  COLOSSUS  00:00:00  00:00:00"]

    def call(self, tool, arguments=None):
        asked.append((tool, arguments))
        if tool == "vice.memory.read":
            start = int(arguments["address"][1:], 16)
            if arguments["size"] == 1000:
                text = shown.pop(0) if len(shown) > 1 else shown[0]
                memory[0x400:0x400 + len(text)] = bytes(c & 0x3F for c in text)
            return {"data": list(memory[start:start + arguments["size"]])}

    (tmp_path / "disk.d64").touch()
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(dump_colossus_runtime.ViceMCPClient, "call", call)
    monkeypatch.setattr(dump_colossus_runtime, "OUTPUT_DIR", tmp_path / "out")
    monkeypatch.setattr(dump_colossus_runtime.time, "sleep", lambda seconds: None)
    monkeypatch.setattr(sys, "argv", ["dump", "--d64", "disk.d64"])
    dump_colossus_runtime.main()
    assert (tmp_path / "out" / "ready.ram.bin").read_bytes() == memory and len(shown) == 1
    asked = dict(asked)
    path = str((tmp_path / "disk.d64").resolve())
    assert asked["vice.disk.attach"]["path"] == asked["vice.autostart"]["path"] == path
    assert asked["vice.autostart"]["program"] == "COLOSSUS 4.0-D" and "index" not in asked["vice.autostart"]
