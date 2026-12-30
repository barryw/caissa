"""ponder and reply of src/game.s: the engine plays the reply that it expects, thinks on, and takes it back. Nobody may see
anything of that but the ticks, and the game is as it was, to the byte. The host is that of test_game.py."""
from random import Random

import chess
import pytest

from test_embed import code
from test_game import (BACK, BESTMOVE, BUSY, BY_DEPTH, BY_MOVE_NOW, BY_TIME, CANCEL, CASTLES, DONE, EVERY_KIND, GAME, GO, HINT,
                       INFO, IS_OVER, MOVE_NOW, MOVED, NO_LIMIT, NO_POSITION, NO_TICK, NOT_THINKING, PLAY, QUIT, RESET, RIVALS,
                       TICK, USE_BOOK, Table, fen, image, shuffles, with_book, x88)  # noqa: F401
from test_shadow import BUILD, MADE, MODEL, POSITIONS, ROOT, make

PONDER, REPLY = GAME + 48, GAME + 51
NO_ANSWER = 10
JIFFY = 16421


class Thinker(Table):
    """A host that lets the engine think while the other is to move."""

    def __init__(self, image, tt_kb=4, **options):
        super().__init__(image, **options)
        self.tt_kb = tt_kb

    def expects(self, move):
        """The table has this move for the position on the board: a move, or its 2 bytes."""
        if isinstance(move, chess.Move):
            move = bytes.fromhex(f"{int(code(move), 16):04x}")[::-1]
        key = int.from_bytes(self.read(self.block + 52, 4), "little")
        places = self.names["table_first"]
        y = (key & (0x1FF if self.tt_kb == 4 else 0xFF)) >> 1
        entry = [key >> 16 & 0xFF, key >> 24, key >> 8 & 0xFF, 0xC1, *move, 0, 0]
        other = self.names["table_second"]
        for page, byte in enumerate(entry):
            self.poke(places + page * 256 + y, byte)
            self.poke(other + page * 256 + y, 0)

    def poke(self, address, byte):
        self.say(f"block {address - self.block & 0xFFFF:x} {byte:02x}")

    def game(self):
        """All that is of the game; of the hashes before it only those that still count."""
        names = self.names
        pieces, log, result, kept = self.memory()
        count = kept[2][0]
        hashes = [plane[100 - count:] for plane in kept[7:11]]
        lists = self.read(names["list_sq"], 68)
        seen = self.look()
        return pieces, log, result, kept[:7], hashes, kept[11:], lists, seen.game_state, seen.count, seen.side

    def guess(self):
        """What the engine has in mind, while it ponders."""
        start, to, piece = self.read(self.names["guess"], 3)
        return chess.Move(start & 7 | start >> 1 & 56, to & 7 | to >> 1 & 56, piece or None)

    def comes(self, move, promotion=None):
        """The other's move, from the hook or an interrupt."""
        self.write(from_=x88(move.from_square), to=x88(move.to_square), promotion=promotion or move.promotion or 0)
        return self.enter(REPLY)

    def ponder(self, when=None, **limits):
        self.write(**{"jiffies": 0, "nodes": 0, "depth": 0, **limits})
        return self.call(PONDER, when)

    def in_vain(self, when=None, **limits):
        """The engine ponders, and nothing comes of it."""
        before = self.game()
        status, said, spent = self.ponder(when, **limits)
        given = self.given()
        assert (status, said) == (NO_ANSWER, []) and self.look().status == NO_ANSWER
        assert self.game() == before and self.given() == given
        return spent

    def answered(self, move, status, said):
        """The guess was right: both moves are played, and heard, as if play and go had been called."""
        assert status == DONE
        at = next(i for i, (kind, *_) in enumerate(said) if kind != INFO)
        for _, _, seen in said[:at]:
            self.board.push(move)
            self.best(seen)
            self.board.pop()
        kind, _, seen = said[at]
        assert kind == MOVED
        self.has(seen, move, self.board)
        assert seen.text == self.board.san(move) and seen.number == len(self.board.move_stack) + 1
        self.board.push(move)
        self.judge()
        assert said[at + 1][0] == self.last()
        rest = said[at + 2:]
        assert rest[0][0] == BESTMOVE
        mine = self.best(rest[0][2])
        self.moved(rest, mine, [BESTMOVE])
        assert self.moves_of_log()[-2:] == [chess.Move(m.from_square, m.to_square, m.promotion if m.promotion != 5 else None)
                                            for m in (move, mine)]
        return rest[0][2]


def test_the_guess_comes_true(image):
    with Thinker(image) as ui:
        ui.set_up()
        games = 0
        for turn in range(6):
            ui.think(nodes=2000)
            there = []

            def ends():
                assert ui.enter(MOVE_NOW) == DONE

            def comes():
                there.append(ui.guess())
                assert there[0] in ui.board.legal_moves
                assert ui.comes(there[0]) == DONE
                assert ui.comes(there[0]) == NOT_THINKING       # it has it already
                ui.ask("t", 60, ends)

            status, said, _ = ui.ponder(("t", 40, comes))
            if not there:                       # it expected nothing
                assert status == NO_ANSWER
                ui.play(next(iter(ui.board.legal_moves)))
                continue
            assert ui.answered(there[0], status, said).why == BY_MOVE_NOW
            games += 1
        assert games >= 3


def test_another_move_comes(image):
    """The search ends, the game is as it was, and goes on with the move that did come. The table is not cleared."""
    with Thinker(image) as ui:
        ui.set_up()
        ui.play("e2e4")
        ui.expects(chess.Move.from_uci("e7e5"))
        other = chess.Move.from_uci("c7c5")

        def comes():
            assert ui.guess() == chess.Move.from_uci("e7e5")
            assert ui.comes(other) == NO_ANSWER
            assert ui.comes(ui.guess()) == NO_ANSWER            # too late
            ui.at = ui.now

        spent = ui.in_vain(("c", 4000000, comes))
        assert spent.cycles - ui.at < 100000
        entries = ui.read(ui.names["table_first"] + 0x300, 256) + ui.read(ui.names["table_second"] + 0x300, 256)
        assert len(entries) - entries.count(0) > 100
        assert any(ui.read(ui.names["history"], 768))
        ui.play(other)
        ui.think(nodes=100)


def test_every_kind_of_guess_is_taken_back_to_the_byte(image):
    """And played again if it was right."""
    kinds = 0
    with Thinker(image) as ui:
        def ends():
            assert ui.enter(CANCEL) == DONE

        for start, moves in EVERY_KIND:
            ui.set_up(start)
            for move in moves.split():
                move = chess.Move.from_uci(move)
                ui.expects(move)

                def comes():
                    assert ui.comes(move) == DONE
                    ui.ask("t", 2, lambda: ui.enter(MOVE_NOW))

                after = ui.board.copy()
                after.push(move)
                ui.in_vain(("t", 1, ends))
                if any(after.legal_moves):
                    status, said, _ = ui.ponder(("t", 1, comes))
                    ui.answered(move, status, said)
                    ui.back()
                    ui.back()
                    kinds += 1
                ui.play(move)
        for start in RIVALS + [CASTLES, fen(POSITIONS[7]), fen(POSITIONS[90]), "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
                               "4k3/8/8/2pP4/1N1K4/8/8/8 w - c6 0 2", "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 65535"]:
            ui.set_up(start)
            for move in list(ui.board.legal_moves):
                ui.expects(move)
                ui.in_vain(("t", 2, ends))
                kinds += 1
    assert kinds > 200


def test_the_positions_of_the_game_count_after_a_guess(image):
    """Repetitions, with many reversible moves behind them: 98 is the most that a guess can come after."""
    random = Random(28)
    with Thinker(image) as ui:
        ui.set_up("r3k2r/8/8/8/8/8/8/R3K2R w - - 0 1")
        while len(ui.board.move_stack) < 98:
            moves = [move for move in ui.board.legal_moves if not ui.board.is_capture(move)]
            for move in random.sample(moves, len(moves)):
                ui.board.push(move)
                fine = not ui.board.is_repetition(2) and any(ui.board.legal_moves)
                ui.board.pop()
                if fine:
                    break
            if len(ui.board.move_stack) in (0, 1, 2, 50, 96, 97):
                for expected in random.sample(list(ui.board.legal_moves), 5):
                    ui.expects(expected)
                    ui.in_vain(("t", 1, CANCEL))
            ui.play(move)
        ui.set_up()
        for move in shuffles(2)[:6]:
            ui.play(move)
        ui.expects(chess.Move.from_uci("f3g1"))
        ui.in_vain(("t", 1, CANCEL))
        for move in shuffles(2)[6:]:
            ui.play(move)
        assert ui.over


def test_no_guess(image):
    """Nothing in the table, no move there, one that is not legal, or one that ends the game: it returns at once."""
    random = Random(4096)
    with Thinker(image) as ui:
        ui.set_up()
        assert ui.in_vain().ticks == 0
        for start, wrong in ((None, "e2e5"), (CASTLES, "e1e3"), ("4k3/8/8/8/8/8/4r3/R3K3 w - - 0 1", "a1a2")):
            ui.set_up(start)
            ui.expects(chess.Move.from_uci(wrong))
            assert ui.in_vain().ticks == 0
        legal = {code(move) for move in ui.board.legal_moves}
        ui.expects(bytes(2))
        assert ui.in_vain().ticks == 0
        for _ in range(300):
            move = random.randbytes(2)
            if f"{int.from_bytes(move, 'little'):x}" not in legal:
                ui.expects(move)
                assert ui.in_vain().ticks == 0
        for start, last in (("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1", "f1f8"), ("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1", "f1f7"),
                            ("4k3/8/8/8/8/8/8/R3K3 w - - 99 80", "a1a2"), ("4k3/8/8/8/8/8/4p3/4K3 w - - 0 1", "e1e2")):
            ui.set_up(start)
            ui.expects(chess.Move.from_uci(last))
            assert ui.in_vain().ticks == 0
            ui.play(last)
            ui.refused(PONDER, IS_OVER, depth=1)


def test_its_time_begins_when_the_move_comes(image):
    with Thinker(image) as ui:
        for jiffies in (20, 90):
            ui.set_up()
            ui.play("e2e4")
            move = chess.Move.from_uci("e7e5")
            ui.expects(move)

            def comes():
                ui.at = ui.now
                assert ui.comes(move) == DONE

            status, said, spent = ui.ponder(("c", 3000000, comes), jiffies=jiffies)
            assert ui.answered(move, status, said).why == BY_TIME
            took = next(cycle for kind, cycle, _ in said if kind == MOVED) - ui.at
            assert (jiffies - 5) * JIFFY < took < jiffies * JIFFY + 200000


def test_the_move_comes_by_an_interrupt_at_any_moment(image):
    """Right or wrong. Before the search has begun it is too early, and the host keeps the move."""
    random = Random(5803)
    told = set()
    with Thinker(image) as ui:
        for n in range(60):
            ui.set_up()
            ui.play("e2e4")
            right, wrong = map(chess.Move.from_uci, ("e7e5", "e7e6"))
            ui.expects(right)
            move = right if n % 3 else wrong

            def comes():
                ui.told = ui.comes(move)
                told.add(ui.told)

            before = ui.game()
            status, said, _ = ui.ponder(("c", random.randrange(10, 100000 if n % 2 else 600000), comes), nodes=300)
            if ui.told == DONE:
                assert move == right
                ui.answered(move, status, said)
            else:
                assert (status, said, ui.game()) == (NO_ANSWER, [], before) and (ui.told == NOT_THINKING or move == wrong)
                ui.play(move)
    assert told == {DONE, NO_ANSWER, NOT_THINKING}


def test_a_move_that_comes_too_early_is_not_taken_for_the_guess(image):
    """The host may write its move while the engine still plays its guess: at every moment of that."""
    with Thinker(image) as ui:
        ui.set_up()
        ui.play("e2e4")
        ui.expects(chess.Move.from_uci("e7e5"))
        early = 0
        for cycle in range(100, 40000, 50):
            told = []
            ui.in_vain(("c", cycle, lambda: told.append(ui.comes(chess.Move.from_uci("e7e6")))), nodes=1)
            early += told == [NOT_THINKING]
        assert early > 100


def test_it_is_ended(image):
    with Thinker(image) as ui:
        right = chess.Move.from_uci("e7e5")

        def begin():
            ui.set_up()
            ui.play("e2e4")
            ui.expects(right)

        for order in (MOVE_NOW, CANCEL, 0):     # 0: the hook says so
            begin()
            ui.in_vain(("t", 30, order))
        begin()
        ui.in_vain(depth=2)                     # it has come to its end, and no move has come
        ui.in_vain(nodes=50)

        def comes_and_ends():
            assert ui.comes(right) == DONE
            ui.ask("t", 35, CANCEL)

        begin()
        before = ui.game()
        status, said, _ = ui.ponder(("t", 30, comes_and_ends))
        assert status == NO_ANSWER and {kind for kind, *_ in said} <= {INFO} and ui.game() == before

        def comes_too_late():
            assert ui.enter(CANCEL) == DONE
            assert ui.comes(right) == NO_ANSWER

        begin()
        ui.in_vain(("t", 30, comes_too_late))
        begin()                                 # it is ready, and waits for nothing
        status, said, _ = ui.ponder(("t", 1, lambda: ui.comes(right)), depth=2)
        assert ui.answered(right, status, said).why == BY_DEPTH


def test_what_is_refused(image):
    with Thinker(image) as ui:
        ui.refused(PONDER, NO_POSITION, depth=1)
        assert ui.call(REPLY)[:2] == (NOT_THINKING, [])
        ui.set_up()
        assert ui.call(REPLY)[:2] == (NOT_THINKING, [])
        for command in (GO, HINT):              # its own time: there is nothing to come
            ui.set_up()
            assert ui.think(command, ("t", 5, REPLY), nodes=60).answer[0] == NOT_THINKING
        for other in range(GAME, GAME + 51, 3):
            if other in (MOVE_NOW, CANCEL) or GAME + 39 <= other < GAME + 48:
                continue
            ui.set_up()
            ui.play("e2e4")
            ui.expects(chess.Move.from_uci("e7e5"))
            assert ui.in_vain(("t", 5, other), nodes=60).answer[0] == BUSY
        ui.set_up()
        for flags, hook in ((NO_TICK, True), (0, False)):
            ui.write(**({"flags": flags} if hook else {"flags": 0, "hook": 0}))
            status, _, _ = ui.ponder()
            assert status == NO_LIMIT


def test_a_promotion_has_to_be_the_same(image):
    with Thinker(image) as ui:
        for promotion, told in ((None, NO_ANSWER), (chess.QUEEN, NO_ANSWER), (chess.KNIGHT, DONE)):
            ui.set_up("4k3/P7/8/8/8/8/8/4K2R w K - 0 1")
            move = chess.Move.from_uci("a7a8n")
            ui.expects(move)

            def comes():
                assert ui.comes(chess.Move(move.from_square, move.to_square, promotion)) == told

            status, said, _ = ui.ponder(("t", 3, comes), nodes=100)
            if told == DONE:
                ui.answered(move, status, said)
            else:
                assert status == NO_ANSWER
        ui.set_up("4k3/P7/8/8/8/8/8/4K2R w K - 0 1")
        move = chess.Move.from_uci("e1g1")
        ui.expects(move)                        # and in no other move it counts, as for play
        status, said, _ = ui.ponder(("t", 3, lambda: ui.comes(move, promotion=5)), nodes=100)
        ui.answered(move, status, said)


def test_a_program_that_is_broken_off(image):
    with Thinker(image) as ui:
        for moment in [("c", at) for at in range(30, 250000, 11003)] + [("t", 9)]:
            ui.set_up()
            ui.play("e2e4")
            ui.expects(chess.Move.from_uci("e7e5"))
            status, _, _ = ui.ponder((*moment, lambda: QUIT))
            assert status is None
            busy = ui.read(ui.names["busy"], 1)[0]
            assert ui.call(RESET)[:2] == (DONE, [])
            if busy:
                ui.refused(PLAY, NO_POSITION)
        ui.set_up()
        ui.play("e2e4")
        ui.think(nodes=100)


def test_without_a_hook_and_without_ticks(image):
    move = chess.Move.from_uci("e7e5")
    with Thinker(image, hook=False) as ui:
        ui.set_up()
        ui.play("e2e4")
        ui.expects(move)
        ui.in_vain(depth=2)
        status, said, _ = ui.ponder(("c", 400000, lambda: ui.comes(move)), depth=3)
        assert (status, said, ui.look().number) == (DONE, [], 3)
    with Thinker(image) as ui:
        ui.set_up()
        ui.play("e2e4")
        ui.expects(move)
        ui.write(flags=NO_TICK)
        status, said, spent = ui.ponder(("c", 400000, lambda: ui.comes(move)), depth=3)
        assert spent.ticks == 0
        ui.answered(move, status, said)


@pytest.mark.parametrize("size", (0, 2))
def test_with_a_smaller_table(image, tmp_path, size):
    made = make("image", f"IMAGE={tmp_path}", f"TT_KB={size}", f"{MADE}/core_sim-tt{size}")
    assert made.returncode == 0, made.stdout + made.stderr
    move = chess.Move.from_uci("e7e5")
    with Thinker(tmp_path / "core", program=f"core_sim-tt{size}", tt_kb=size) as ui:
        ui.set_up()
        ui.play("e2e4")
        if not size:
            assert ui.in_vain().ticks == 0
            return
        key = int.from_bytes(ui.read(ui.block + 52, 4), "little")
        y = (key & 0xFF) >> 1
        entry = [key >> 16 & 0xFF, key >> 24, key >> 8 & 0xFF, 0xC1, 0x64, 0x44, 0, 0]
        for page, byte in enumerate(entry):
            ui.poke(ui.names["table_first"] + page * 256 + y, byte)
        status, said, _ = ui.ponder(("t", 9, lambda: ui.comes(move)), nodes=300)
        ui.answered(move, status, said)


def test_with_the_book(with_book):
    """Of a position in the book it does not think: the book has the answer when the move has come."""
    with Thinker(with_book) as ui:
        ui.set_up()
        ui.write(flags=USE_BOOK)
        ui.think(nodes=100)
        ui.expects(next(iter(ui.board.legal_moves)))
        before = ui.game()
        status, said, _ = ui.ponder(nodes=100)
        assert (status, said, ui.game()) == (NO_ANSWER, [], before)


def test_the_guess_is_not_in_the_block(image):
    """What the host has written there stays, or a reply with an old move would be taken for the right one."""
    with Thinker(image) as ui:
        ui.set_up()
        ui.play("e2e4")
        ui.expects(chess.Move.from_uci("e7e5"))
        ui.write(from_=0x55, to=0x66, promotion=3)

        def looks():
            seen = ui.look()
            assert (seen.from_, seen.to, seen.promotion) == (0x55, 0x66, 3)
            assert ui.enter(REPLY) == NO_ANSWER

        assert ui.ponder(("t", 9, looks))[0] == NO_ANSWER
        seen = ui.look()
        assert (seen.from_, seen.to, seen.promotion) == (0x55, 0x66, 3)
