"""The commands and events of src/game.s, for whoever writes a user interface: core_sim --ui is the 6502 and the host's
memory, this is the interface, and python-chess says what is right. Table is the referee: it knows which events each
command has to bring, in which order and with which facts, and accepts nothing else."""
import os
import shutil
import subprocess
import sys
from random import Random
from types import SimpleNamespace

import chess
import pytest

from test_core import MODEL, ask
from test_embed import code, state
from test_shadow import BUILD, MOST_MOVES, POSITIONS, RARE_LINES, ROOT, make, symbols

GAME = 0x5800
COMMANDS = ("NEW_GAME", "FROM_FEN", "FROM_BOARD", "PLAY", "BACK", "GO", "HINT", "MOVE_NOW", "CANCEL", "RESIGN", "DRAW",
            "FLAG", "TARGETS", "WRITE_TEXT", "READ_TEXT", "RESET")
(NEW_GAME, FROM_FEN, FROM_BOARD, PLAY, BACK, GO, HINT, MOVE_NOW, CANCEL, RESIGN, DRAW, FLAG, TARGETS, WRITE_TEXT,
 READ_TEXT, RESET) = range(GAME, GAME + 48, 3)
TICK, THINKING, INFO, BESTMOVE, HINTED, MOVED, UNMOVED, POSITION, TURN, GAMEOVER, REFUSED = range(0, 22, 2)
(DONE, BAD_POSITION, BAD_MOVE, NO_TAKE_BACK, NO_POSITION, NO_LIMIT, IS_OVER, WHICH_PIECE, BUSY,
 NOT_THINKING) = range(10)
WHITE_WON, BLACK_WON, DRAWN = 1, 2, 3
CHECKMATE, STALEMATE, REPEATED, FIFTY_MOVES, INSUFFICIENT, RESIGNED, AGREED, FLAG_FELL = range(2, 10)
BY_DEPTH, BY_NODES, BY_TIME, BY_MOVE_NOW, BY_BOOK, BY_CANCEL = range(1, 7)
NONE = 0xFF
USE_BOOK, NO_TICK = 1, 2        # flags
ASK, QUIT = 0xFFFF, -1

FIELDS = {"status": (0, 1), "flags": (1, 1), "move": (4, 2), "jiffies": (6, 2), "nodes": (8, 4), "depth": (12, 1),
          "callback": (13, 2), "log": (15, 2), "log_max": (17, 2), "best": (19, 2), "score": (21, 2),
          "nodes_done": (23, 4), "depth_done": (27, 1),
          "game_state": (28, 1), "count": (29, 1), "list": (30, 2), "log_count": (32, 2), "stopped": (34, 1),
          "valid": (35, 1), "trouble": (36, 1), "hook": (37, 2), "side": (39, 1), "result": (40, 1), "why": (41, 1), "piece": (42, 1),
          "taken": (43, 1), "taken_at": (44, 1), "rook_from": (45, 1), "rook_to": (46, 1), "from_": (47, 1),
          "to": (48, 1), "promotion": (49, 1), "number": (50, 2), "check": (52, 4)}


def x88(square):
    return square + (square & 56)


def fen(position):
    """Of a line of the protocol."""
    kind, _, moves = position.partition(" moves ")
    board = chess.Board() if kind == "startpos" else chess.Board(kind.removeprefix("fen "))
    for move in moves.split():
        board.push_uci(move)
    return board.fen()


def number(piece):
    return piece.piece_type + 8 * (not piece.color) if piece else 0


def facts(move, board):
    """What an event says of a move in this position."""
    piece = board.piece_at(move.from_square)
    en_passant, castling = board.is_en_passant(move), board.is_castling(move)
    at = chess.square(chess.square_file(move.to_square), chess.square_rank(move.from_square)) if en_passant else move.to_square
    rook = [NONE, NONE]
    if castling:
        rank, short = move.from_square & 56, move.to_square > move.from_square
        rook = [x88(rank + (7 if short else 0)), x88(rank + (5 if short else 3))]
    taken = board.piece_at(at) if board.is_capture(move) else None
    return dict(from_=x88(move.from_square), to=x88(move.to_square), promotion=move.promotion or 0, piece=number(piece),
                taken=number(taken), taken_at=x88(at) if taken else NONE, rook_from=rook[0], rook_to=rook[1])


class Machine:
    """A core and its host's memory."""

    def __init__(self, image, hook=True, log=600, program="core_sim"):
        self.process = subprocess.Popen([BUILD / program, image, "--ui"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True)
        self.names = symbols(image)
        self.block = self.names["image_start"] + 0x40
        if hook:
            self.say("hook")
        self.say(f"log {log}")

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.process.stdin.close()
        assert self.process.wait() == 0, self.process.stderr.read()
        self.process.stdout.close()
        self.process.stderr.close()

    def say(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()

    def hear(self):
        line = self.process.stdout.readline()
        assert line, self.process.stderr.read()         # it has ended
        return line.split()

    def write(self, **fields):
        for name, value in fields.items():
            at, size = FIELDS[name]
            self.say(f"block {at:x} {value.to_bytes(size, 'little').hex()}")

    def read(self, address, count):
        self.say(f"read {address:x} {count}")
        return bytes.fromhex("".join(self.hear()))

    def look(self, data=None):
        data = data or self.read(self.block, 64)
        seen = {name: int.from_bytes(data[at:at + size], "little", signed=name == "score")
                for name, (at, size) in FIELDS.items()}
        return SimpleNamespace(**seen, text=data[56:64].split(b"\0")[0].decode("latin-1"), wire=data[47:56])

    def pieces(self):
        """As a UI finds them, by the address in the header."""
        at = int.from_bytes(self.read(self.block - 3, 2), "little")
        data = self.read(at, 120)
        return [data[x88(square)] for square in chess.SQUARES]

    def moves(self, seen):
        data = self.read(seen.list, 2 * seen.count)
        return sorted(f"{int.from_bytes(data[i:i + 2], 'little'):x}" for i in range(0, len(data), 2))

    def moves_of_log(self, count=None):
        count = self.look().log_count if count is None else count
        data = self.read(self.look().log, 2 * count)
        return [chess.Move(*(at & 7 | at >> 1 & 56 for at in (data[i], data[i + 1] & 0x77)),
                           {0x08: 4, 0x80: 3, 0x88: 2}.get(data[i + 1] & 0x88)) for i in range(0, len(data), 2)]

    def hears(self, kind, at, seen):
        """For a UI that wants to know at once."""

    def ask(self, what, n, command):
        if callable(command):
            self.act, command = command, ASK
        self.say(f"when {what} {n} {command:x}")

    def host_acts(self):
        self.say("quit" if self.act() == QUIT else "on")

    def enter(self, command):
        """From the function of ask."""
        self.say(f"enter {command:x}")
        return int(self.hear()[1])

    def call(self, command, when=None):
        """when: (what, n, command) as in core_sim --ui. Returns the status, the events with what each of them saw, and
        the numbers of the last line; among them answer, what the call of when was told.
        In place of the command there may be a function: it is called at that moment, and can read, write, enter commands,
        and ask for the next such moment. If it returns QUIT the command never does, and the status is None."""
        if when:
            self.ask(*when)
        self.say(f"call {command:x}")
        events, answer = [], None
        while True:
            line = self.hear()
            if line[0] == "event":
                events.append((int(line[1]), int(line[2]), self.look(bytes.fromhex(line[3]))))
                self.hears(*events[-1])
            elif line[0] == "answer":
                answer = int(line[1]), len(events)
            elif line[0] == "asks":
                self.now = int(line[1])
                self.host_acts()
            elif line[0] == "broken":
                return None, events, None
            else:
                break
        numbers = dict(zip(line[::2], map(int, line[1::2])))
        assert numbers["stack"] <= 48 and numbers["gap"] <= 50000, numbers
        return numbers.pop("status"), events, SimpleNamespace(**numbers, answer=answer)


class Table(Machine):
    """A game on a board of python-chess beside the core's."""

    def __init__(self, image, **options):
        super().__init__(image, **options)
        self.board = chess.Board()
        self.over = None        # result and game_state
        self.hooked = options.get("hook", True)

    # -- what has to be heard --

    def expect(self, said, kinds):
        """The numbers of the events, but for INFO."""
        assert [kind for kind, *_ in said if kind != INFO] == kinds * self.hooked, said

    def judge(self):
        legal = list(self.board.legal_moves)
        now = state(self.board, legal)
        if now == CHECKMATE:
            self.over = (BLACK_WON if self.board.turn else WHITE_WON), now
        else:
            self.over = (DRAWN, now) if now > CHECKMATE else None
        return legal, now

    def stands(self, seen=None):
        """The position and the state of the game are right, in the block and on the board."""
        seen = seen or self.look()
        legal, now = self.judge()
        assert (seen.side, seen.number, bool(seen.valid)) == (8 * (not self.board.turn), len(self.board.move_stack), True)
        assert (seen.game_state, seen.count) == (now, len(legal))
        assert self.pieces() == [number(self.board.piece_at(square)) for square in chess.SQUARES]

    def ends(self, said):
        """TURN or GAMEOVER, the last event of a command that has changed the position."""
        self.stands()
        if said:
            _, _, seen = said[-1]
            result, now = self.over or (0, state(self.board, list(self.board.legal_moves)))
            assert (seen.result, seen.game_state, seen.status) == (result, now, 0)
            assert seen.count == self.board.legal_moves.count()
        assert self.moves(self.look()) == sorted(map(code, self.board.legal_moves))
        assert self.look().result == (self.over or (0,))[0]

    def last(self):
        return GAMEOVER if self.over else TURN

    def has(self, seen, move, board):
        want = facts(move, board)
        assert {name: getattr(seen, name) for name in want} == want, (move, board.fen())

    # -- the commands --

    def set_up(self, fen=None, as_bytes=False):
        if fen is None:
            command, self.board = NEW_GAME, chess.Board()
        else:
            self.board = chess.Board(fen)
            command = FROM_BOARD if as_bytes else FROM_FEN
            if as_bytes:
                board = self.board
                cells = [number(board.piece_at(square ^ 56)) for square in chess.SQUARES]
                rights = sum(bit for bit, right in ((1, chess.BB_H1), (2, chess.BB_A1), (4, chess.BB_H8), (8, chess.BB_A8))
                             if board.castling_rights & right)
                cells += [8 * (not board.turn), rights, NONE if board.ep_square is None else x88(board.ep_square),
                          board.halfmove_clock, *board.fullmove_number.to_bytes(2, "little")]
                self.say(f"bytes {bytes(cells).hex()}")
            else:
                self.say(f"fen {fen}")
        status, said, _ = self.call(command)
        assert status == DONE
        self.judge()
        self.expect(said, [POSITION, self.last()])
        self.ends(said)
        return said

    def refused(self, command, status, **fields):
        """And nothing has changed but the answer."""
        self.write(**fields)
        before = self.memory()
        answer, said, _ = self.call(command)
        assert answer == status and self.look().status == status, (COMMANDS[(command - GAME) // 3], answer)
        self.expect(said, [REFUSED])
        assert not said or said[0][2].status == status
        assert self.memory() == before
        return said

    def memory(self):
        """All that is of the game, between calls: position, repetition, log, what it began with, result, number, hash."""
        names, seen = self.names, self.look()
        away = names["zp_exchange"] - names["ZP"]
        kept = [(names["fullmove"], 2), (names["halfmoves"], 1), (names["reversibles"], 1),
                (names["start_position"], 70), (self.block + 32, 2), (self.block + 35, 1), (self.block + 50, 6),
                *((names["past_hash"] + i * names["PAST"], names["now_hash"] - names["past_hash"] + 1) for i in range(4)),
                *((names[name] + away, size) for name, size in
                  (("side", 1), ("castle", 1), ("ep", 1), ("others", 2), ("king_w", 2), ("king_b", 2)))]
        log = self.moves_of_log() if seen.valid else None
        return self.pieces(), log, seen.result, [self.read(*piece) for piece in kept]

    def given(self):
        """What the host has written for the next commands: limits, callback, log and hook among it."""
        return self.read(self.block + 1, 3), self.read(self.block + 6, 13), self.read(self.block + 37, 2)

    def play(self, move, promotion=None):
        move = chess.Move.from_uci(move) if isinstance(move, str) else move
        self.write(from_=x88(move.from_square), to=x88(move.to_square), promotion=promotion or move.promotion or 0)
        status, said, spent = self.call(PLAY)
        assert status == DONE, (move, self.board.fen())
        self.moved(said, move)
        return said, spent

    def moved(self, said, move, first=()):
        before, san = self.board.copy(), self.board.san(move)
        self.board.push(move)
        self.judge()
        self.expect(said, [*first, MOVED, self.last()])
        if said:
            _, _, seen = said[-2]
            self.has(seen, move, before)
            assert seen.text == san
            self.stands(seen)
        self.ends(said)

    def back(self):
        given = self.given()
        status, said, _ = self.call(BACK)
        assert status == DONE and self.given() == given
        move = self.board.pop()
        self.judge()
        self.expect(said, [UNMOVED, self.last()])
        if said:
            _, _, seen = said[0]
            self.has(seen, move, self.board)
            self.stands(seen)
        self.ends(said)

    def best(self, seen):
        """The move that the core has found, as from, to and promotion say it."""
        def square(at):
            return at & 7 | at >> 1 & 56
        move = chess.Move(square(seen.from_), square(seen.to), seen.promotion or None)
        assert move in self.board.legal_moves and code(move) == f"{seen.best:x}"
        return move

    def think(self, command=GO, when=None, why=None, **limits):
        """GO, or HINT; what it says on the way is right, and so is what it leaves."""
        self.write(**{"jiffies": 0, "nodes": 0, "depth": 0, **limits})
        before, given = self.memory(), self.given()
        status, said, spent = self.call(command, when)
        assert status == DONE and self.given() == given
        if self.hooked:
            assert said[0][0] == THINKING
            at = next(i for i, (kind, *_) in enumerate(said) if kind in (BESTMOVE, HINTED))
            for kind, _, seen in said[1:at]:
                assert kind == INFO
                self.best(seen)
        seen = said[at][2] if self.hooked else self.look()
        assert why is None or seen.why == why, seen.why
        move = self.best(seen)
        if command == HINT or seen.why == BY_CANCEL:
            self.expect(said, [THINKING, HINTED if command == HINT else BESTMOVE])
            assert self.memory() == before
        else:
            self.moved(said, move, [THINKING, BESTMOVE])
        spent.said, spent.seen, spent.move = said, seen, move
        return spent

    def finish(self, command, loser, game_state, result):
        """RESIGN, DRAW or FLAG."""
        self.write(side=loser)
        status, said, _ = self.call(command)
        assert status == DONE
        self.expect(said, [GAMEOVER])
        for seen in [self.look()] + [seen for _, _, seen in said]:
            assert (seen.result, seen.game_state) == (result, game_state)


@pytest.fixture(scope="module")
def image():
    made = make("image", "build/6502/core_sim", "build/6502/core_sim-tt2", MODEL.relative_to(ROOT))
    assert made.returncode == 0, made.stdout + made.stderr
    return BUILD / "core"


@pytest.fixture(scope="module")
def with_book(image, tmp_path_factory):
    where = tmp_path_factory.mktemp("book")
    made = make("image", f"IMAGE={where}", "BOOK=1", "WORK=0x8800", "TT=0xC000", "ZP=0x60")
    assert made.returncode == 0, made.stdout + made.stderr
    return where / "core"


# ---- the order of a whole game ----

# Castling both ways for both sides, en passant by both, promotions with a capture and without, checks and captures. Each
# move is taken back and played again.
EVERY_KIND = [(None, "e2e4 g8f6 e4e5 d7d5 e5d6 c7c5 g1f3 b8c6 f1c4 g7g6 e1g1 f8g7 d2d3 e8g8"),
              (None, "d2d4 b8c6 d4d5 e7e5 d5e6 d8g5 e6f7 e8d8 f7g8n g5c1 d1c1 d7d5"),
              ("r3k2r/3pp3/8/8/8/8/3PP3/R3K2R w KQkq - 0 1", "e1c1 e8c8 c1b1 c8b8"),
              ("n1n1k3/1P6/8/8/8/8/6p1/4K2N w - - 0 1", "b7a8b g2h1r e1d2 h1a1"),
              ("4k3/8/8/8/3p4/8/2P5/4K3 w - - 0 1", "c2c4 d4c3 e1d1 c3c2 d1e1 c2c1q")]
CASTLES = "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"
# Two rivals on the file, on the rank, on both: SAN has to tell them apart. A pinned one is none.
RIVALS = ["4k3/8/8/8/R6R/8/8/4K3 w - - 0 1", "4k3/R7/8/8/8/8/8/R3K3 w - - 0 1", "7k/8/8/1Q1Q4/8/1Q6/8/K7 w - - 0 1",
          "4k3/8/8/b7/8/2N5/8/4K1N1 w - - 0 1", "4k3/4r3/8/8/8/2N5/4N3/4K3 w - - 0 1"]


def test_every_kind_of_move_forth_back_and_forth(image):
    with Table(image) as ui:
        for start, moves in EVERY_KIND:
            ui.set_up(start)
            for move in moves.split():
                ui.play(move)
                ui.back()
                ui.play(move)
            while ui.board.move_stack:
                ui.back()
            ui.refused(BACK, NO_TAKE_BACK)


def test_text_of_every_move(image):
    """In each of these positions each legal move, in SAN by the event, and as e2e4 by WRITE_TEXT and READ_TEXT."""
    with Table(image) as ui:
        for start in RIVALS + [fen(POSITIONS[7]), fen(POSITIONS[90]), "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
                             "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 1", "7k/5Q2/8/6K1/8/8/8/8 w - - 0 1"]:
            ui.set_up(start)
            for move in list(ui.board.legal_moves):
                for name in (move.uci(), move.uci().upper()):
                    ui.say(f"block 38 {name.encode().hex()}00")
                    ui.write(from_=0x55, to=0x55, promotion=9)
                    assert ui.call(READ_TEXT)[:2] == (DONE, [])
                    seen = ui.look()
                    ui.has(SimpleNamespace(**{**facts(move, ui.board), **{n: getattr(seen, n) for n in ("from_", "to", "promotion")}}),
                           move, ui.board)
                ui.say("block 38 " + "AA" * 8)
                assert ui.call(WRITE_TEXT)[:2] == (DONE, [])
                assert ui.look().text == move.uci()
                ui.play(move)
                ui.back()
        for wrong in ("", "e", "e2", "e2e", "e9e4", "i2e4", "e2e4k", "e7e8p", "e7e8x", "e0e4", "--", "e7e8qx", "e7e8q8", "e2e4e5"):
            ui.say(f"block 38 {wrong.encode().hex()}00")
            assert ui.call(READ_TEXT)[:2] == (BAD_MOVE, []), wrong


def test_targets_and_pieces_of_every_square(image):
    with Table(image) as ui:
        for start in [fen(POSITIONS[7]), fen(POSITIONS[90]), "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", CASTLES,
                      # In check from a pawn that a pawn can take en passant. A knight that goes to that square takes nothing.
                      "4k3/8/8/2pP4/1N1K4/8/8/8 w - c6 0 2", "8/8/8/1n1k4/2Pp4/8/8/4K3 b - c3 0 2"]:
            ui.set_up(start)
            before = ui.memory()
            for square in chess.SQUARES:
                ui.write(from_=x88(square))
                assert ui.call(TARGETS)[:2] == (DONE, [])
                seen = ui.look()
                squares = ui.read(seen.list, seen.count)
                want = {x88(move.to_square) for move in ui.board.legal_moves if move.from_square == square}
                assert len(squares) == len(want) and set(squares) == want
            assert ui.memory() == before


def shuffles(times):
    return ("g1f3 g8f6 f3g1 f6g8 " * times).split()


ENDS = [(None, "f2f3 e7e5 g2g4 d8h4", BLACK_WON, CHECKMATE), (None, "e2e4 e7e5 f1c4 b8c6 d1h5 g8f6 h5f7", WHITE_WON, CHECKMATE),
        ("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1", "f1f7", DRAWN, STALEMATE), (None, " ".join(shuffles(2)), DRAWN, REPEATED),
        ("4k3/8/8/8/8/8/8/R3K3 w - - 99 80", "a1a2", DRAWN, FIFTY_MOVES),
        ("4k3/8/8/8/8/8/4p3/4K3 w - - 0 1", "e1e2", DRAWN, INSUFFICIENT)]


@pytest.mark.parametrize("hook", (True, False))
def test_each_end_of_a_game(image, hook):
    """The rules' ends, and those that the host tells. After each only a new game or a take back goes on."""
    with Table(image, hook=hook) as ui:
        for start, moves, *want in ENDS:
            ui.set_up(start)
            for move in moves.split():
                assert not ui.over
                ui.play(move)
            assert list(ui.over) == want
            for command in (PLAY, GO, HINT, RESIGN, DRAW, FLAG, TARGETS):
                ui.refused(command, IS_OVER, depth=1)
            ui.back()
            ui.play(moves.split()[-1])
            ui.set_up(ui.board.fen())           # and set up as it ended
        ui.set_up()
        ui.play("e2e4")
        for command, loser, *want in ((RESIGN, 0, RESIGNED, BLACK_WON), (RESIGN, 8, RESIGNED, WHITE_WON),
                                      (FLAG, 0, FLAG_FELL, BLACK_WON), (FLAG, 8, FLAG_FELL, WHITE_WON), (DRAW, 0, AGREED, DRAWN)):
            ui.finish(command, loser, *want)
            for other in (PLAY, GO, HINT, RESIGN, DRAW, FLAG, TARGETS):
                ui.refused(other, IS_OVER, depth=1)
            ui.back()
            ui.play("d2d4")
            ui.finish(command, loser, *want)
            ui.set_up()
            ui.play("e2e4")


def test_a_game_of_more_than_255_half_moves(image):
    """The number of half-moves has two bytes, and the log more than two pages."""
    random = Random(2512)
    with Table(image) as ui:
        ui.set_up()
        while len(ui.board.move_stack) < 260:
            for move in random.sample(list(ui.board.legal_moves), ui.board.legal_moves.count()):
                ui.board.push(move)
                goes_on = state(ui.board, list(ui.board.legal_moves)) < CHECKMATE and ui.board.occupied.bit_count() > 8
                ui.board.pop()
                if goes_on:
                    break
            ui.play(move)
        assert [move.uci()[:4] for move in ui.moves_of_log()] == [move.uci()[:4] for move in ui.board.move_stack]
        while len(ui.board.move_stack) > 252:
            ui.back()
        ui.think(depth=1)


def test_a_position_with_218_moves(image):
    """No position has more. The list does not fit in 256 bytes."""
    with Table(image) as ui:
        ui.set_up(fen(MOST_MOVES))
        assert ui.look().count == 218
        for square in chess.SquareSet(ui.board.occupied_co[chess.WHITE]):
            ui.write(from_=x88(square))
            assert ui.call(TARGETS)[:2] == (DONE, [])
            assert ui.look().count == len({move.to_square for move in ui.board.legal_moves if move.from_square == square})
        ui.think(command=HINT, nodes=300)
        ui.play("e5e8")


@pytest.mark.parametrize("now, then", ((254, 255), (255, 256), (65534, 65535), (65535, 65535)))
def test_the_number_of_the_move(image, now, then):
    with Table(image) as ui:
        ui.set_up(f"4k3/8/8/8/8/8/8/R3K3 b - - 0 {now}")
        ui.play("e8d7")
        assert int.from_bytes(ui.read(ui.names["fullmove"], 2), "little") == then


# ---- commands in each state ----

def test_what_is_refused(image):
    with Table(image) as ui:
        for command in (PLAY, BACK, GO, HINT, RESIGN, DRAW, FLAG, TARGETS):
            ui.refused(command, NO_POSITION, depth=1)
        assert ui.call(RESET)[:2] == (DONE, []) and not ui.look().valid
        for command in (MOVE_NOW, CANCEL):
            assert ui.call(command)[:2] == (NOT_THINKING, [])
        ui.set_up("4k3/P7/8/8/8/8/8/4K2R w K - 0 1")
        for command in (MOVE_NOW, CANCEL):
            assert ui.call(command)[:2] == (NOT_THINKING, [])
        for start, to, promotion, status in (
                (0x60, 0x70, 0, WHICH_PIECE), (0x60, 0x70, 1, BAD_MOVE), (0x60, 0x70, 6, BAD_MOVE), (0x60, 0x70, 0xFF, BAD_MOVE),
                (0x60, 0x71, 0, BAD_MOVE), (0x60, 0x71, 5, BAD_MOVE), (0x04, 0x24, 0, BAD_MOVE), (0x74, 0x64, 0, BAD_MOVE),
                (0x04, 0x0C, 0, BAD_MOVE), (0x04, 0x86, 0, BAD_MOVE), (0xFF, 0x04, 0, BAD_MOVE), (0x33, 0x34, 0, BAD_MOVE),
                (0x04, 0x04, 0, BAD_MOVE), (0x60, 0x78, 5, BAD_MOVE), (0x60, 0xF0, 5, BAD_MOVE)):
            ui.refused(PLAY, status, from_=start, to=to, promotion=promotion)
        ui.refused(BACK, NO_TAKE_BACK)
        ui.think(HINT, ("t", 300, MOVE_NOW), why=BY_MOVE_NOW)       # with a hook a search needs no limit
        ui.play("e1g1", promotion=5)            # which is of no use here, and does no harm
        ui.play("e8d8")
        ui.think(depth=2, why=BY_DEPTH)
        ui.set_up()
        ui.play("e2e4")
        ui.write(number=255)
        for command, number_now in ((HINT, 255), (GO, 256), (BACK, 255)):       # the number has two bytes
            ui.write(nodes=9)
            assert ui.call(command)[0] == DONE and ui.look().number == number_now
        ui.say("fen no position at all")
        status, said, _ = ui.call(FROM_FEN)
        assert (status, [kind for kind, *_ in said]) == (BAD_POSITION, [REFUSED])
        ui.refused(PLAY, NO_POSITION)
        ui.set_up(as_bytes=True, fen="r3k2r/8/8/3pP3/8/8/8/R3K2R w KQkq d6 0 7")
        ui.play("e5d6")
    with Table(image, hook=False) as ui:
        ui.set_up()
        for command in (GO, HINT):
            ui.refused(command, NO_LIMIT, depth=0, nodes=0, jiffies=0)
            ui.refused(command, NO_LIMIT, depth=1, jiffies=9)       # who would tell the time?
    with Table(image) as ui:                    # nor does anyone tell it without a tick
        ui.set_up()
        for command in (GO, HINT):
            ui.refused(command, NO_LIMIT, depth=0, nodes=0, jiffies=0, flags=NO_TICK)
            ui.refused(command, NO_LIMIT, depth=1, jiffies=9)
            ui.refused(command, NO_LIMIT, nodes=1)
    with Table(image, log=2) as ui:             # a game that is longer than its log goes on, but not back
        ui.set_up()
        for move in shuffles(1)[:3]:
            ui.play(move)
        ui.refused(BACK, NO_TAKE_BACK)


@pytest.mark.parametrize("command", (GO, HINT))
def test_from_the_hook_only_four_calls_are_taken(image, command):
    """In every event of a search and in a tick; whatever else is called answers BUSY, and the search is as without it."""
    with Table(image) as ui:
        ui.set_up()
        alone = ui.think(command, nodes=60)
        kinds = [kind for kind, *_ in alone.said]
        count = 0
        for n in range(1, len(kinds) + 1):
            for other in (NEW_GAME, FROM_FEN, FROM_BOARD, PLAY, BACK, GO, HINT, RESIGN, DRAW, FLAG, TARGETS):
                ui.set_up()
                spent = ui.think(command, ("e", n, other), nodes=60)
                assert spent.answer == (BUSY, n) and spent.move == alone.move and spent.seen.score == alone.seen.score
                count += 1
            if kinds[n - 1] in (BESTMOVE, HINTED):
                break
        ui.set_up()
        assert ui.think(command, ("t", 20, PLAY), nodes=60).answer[0] == BUSY
        assert count >= 30
        for n, kind in enumerate(kinds, 1):     # these two are for a search, and there is none any more in the last events
            for order, why in ((MOVE_NOW, BY_MOVE_NOW), (CANCEL, BY_CANCEL)):
                ui.set_up()
                ended = n >= kinds.index(BESTMOVE if command == GO else HINTED) + 1
                spent = ui.think(command, ("e", n, order), nodes=60)
                assert spent.answer[0] == (NOT_THINKING if ended else DONE)
                assert spent.seen.why == (BY_NODES if ended else why)
        for text in (WRITE_TEXT, READ_TEXT):
            ui.set_up()
            ui.say("block 38 " + b"a2a4\0".hex())
            ui.write(nodes=60)
            assert ui.call(command, ("e", 1, text))[2].answer[0] == DONE
            if command == GO:
                ui.board.push(ui.best(ui.look()))


def test_a_command_in_the_events_of_any_other_is_busy(image):
    """The last ones of each command among them, refused ones too; and the hook's own cannot be told from none."""
    others = (NEW_GAME, FROM_FEN, FROM_BOARD, PLAY, BACK, GO, HINT, RESIGN, DRAW, FLAG, TARGETS)
    with Table(image) as ui:
        def run(command, when=None):
            """In a game that has just begun. What is heard, and what is there then."""
            ui.set_up("4k3/P7/8/8/8/8/8/4K2R w K - 0 1")
            ui.play("h1h2")
            ui.write(from_=0x74, to=0x65, promotion=0, nodes=9)
            if command == FROM_FEN:
                ui.say("fen no position at all")
            status, said, spent = ui.call(command, when)
            if when:
                assert spent.answer == (BUSY, when[1])
            ui.over = None
            return status, [(kind, vars(seen)) for kind, _, seen in said], ui.look() if command == FROM_FEN else ui.memory()

        for command in (NEW_GAME, FROM_FEN, PLAY, BACK, GO, HINT, RESIGN, DRAW, FLAG):
            run(command)                        # what a search has left in the block is the same then
            alone = run(command)
            for n in range(1, len(alone[1]) + 1):
                for other in others:
                    assert run(command, ("e", n, other)) == alone


def test_what_the_hook_writes_does_not_change_what_is_played_or_told(image):
    """caissa_play, caissa_resign and others of the C header write their fields before they hear that the core is busy,
    and read_text writes a move. In each event, and in a tick."""
    def acts():
        ui.write(from_=0x10, to=0x30, promotion=3)
        if not ui.at_last:                         # what is written then stays there
            ui.write(side=8 - ui.look().side)
        ui.say("block 38 " + b"a2a4\0".hex())
        assert ui.enter(READ_TEXT) == DONE
        assert ui.enter(FLAG) == BUSY

    with Table(image) as ui:
        for start in (None, "k7/8/K7/8/8/8/8/6R1 w - - 0 1", "6k1/8/8/8/8/8/PP6/r1K5 w - - 0 1"):
            ui.set_up(start)
            alone = ui.think(depth=2)
            mate = ui.over
            kinds = [kind for kind, *_ in alone.said]
            for when in [("t", 1), ("t", 9)] + [("e", n) for n in range(1, len(kinds) + 1)]:
                ui.set_up(start)
                ui.at_last = when == ("e", len(kinds))
                spent = ui.think(depth=2, when=(*when, acts))
                assert spent.move == alone.move and ui.over == mate
        assert mate is None
        ui.at_last = False
        for start, move in ((None, "e2e4"), ("k7/8/1K6/8/8/8/8/6R1 w - - 0 1", "g1g8"), ("4k3/8/8/8/8/1q6/r7/4K3 b - - 0 1", "b3b1")):
            ui.set_up(start)
            move = chess.Move.from_uci(move)
            ui.write(from_=x88(move.from_square), to=x88(move.to_square), promotion=0)
            status, said, _ = ui.call(PLAY, ("e", 1, acts))
            assert status == DONE
            ui.moved(said, move)
            ui.write(from_=0)
            status, said, _ = ui.call(BACK, ("e", 1, acts))
            ui.board.pop()
            assert status == DONE and said[-1][2].side == 8 * (not ui.board.turn)


def test_the_hook_may_go_in_the_middle_of_a_search(image):
    """Its address set to 0, or the high byte alone: nothing is heard from there on, and the search is the same."""
    with Table(image) as ui:
        hook = ui.look().hook
        ui.set_up()
        alone = ui.think(HINT, nodes=300)
        kinds = [kind for kind, *_ in alone.said]
        assert INFO in kinds

        def acts():
            ui.write(hook=ui.gone)

        for command, gone in ((HINT, 0), (GO, 0x44)):
            for when in [("e", n) for n in range(1, len(kinds) + 1)] + [("t", 1), ("t", 50), ("c", 100000)]:
                ui.write(hook=hook)
                ui.set_up()
                ui.gone = gone
                status, said, _ = ui.call(command, (*when, acts))
                assert status == DONE and (when[0] != "e" or len(said) == when[1])
                seen = ui.look()
                assert (seen.best, seen.score, seen.nodes_done) == (alone.seen.best, alone.seen.score, alone.seen.nodes_done)
                assert seen.why == BY_NODES


# ---- a program that is broken off ----

def quits():
    return QUIT


def test_after_a_command_that_never_returned(image):
    """At any instruction of any command, or in any event, the program is gone, and its zero page with it. RESET, and a
    new game is as any; where the core was not at work, the old one goes on, and else there is no position."""
    whole = lost = 0
    with Table(image) as ui:
        def broken(command, when, start="4k3/P7/8/8/8/8/8/4K2R w K - 0 1"):
            """Is there still a position? The same game goes on then."""
            ui.set_up(start)
            ui.play("h1h2")
            ui.play("e8d7")
            ui.write(from_=0x60, to=0x70, promotion=5, nodes=30, jiffies=0, depth=0)
            given = ui.given()
            status, said, _ = ui.call(command, when)
            ui.over = None
            if status is not None:
                return None                     # it has returned before that
            busy, thinking = ui.read(ui.names["busy"], 2)
            assert not busy or ui.call(PLAY)[:2] == (BUSY, [])
            assert ui.call(RESET)[:2] == (DONE, []) and ui.given() == given
            if not busy:
                return None                     # it had not begun, or had just ended
            seen = ui.look()
            assert not seen.stopped and not seen.trouble
            assert bool(seen.valid) == (busy == 2 and not thinking)
            if seen.valid:
                if seen.number == 3:
                    ui.board.push(chess.Move.from_uci("a7a8q") if command == PLAY else ui.best(seen))
                elif seen.number == 1:
                    ui.board.pop()
                if seen.result:
                    ui.refused(GO, IS_OVER)
                    ui.back()
                    return True
                ui.think(HINT, nodes=30)
                ui.think(nodes=30)
                ui.back()
                ui.back()
            else:
                ui.refused(GO, NO_POSITION, depth=1)
                moves = ui.moves_of_log(seen.number)            # but it can be played again
                assert [move.uci() for move in moves[:2]] == ["h1h2", "e8d7"][:len(moves)] and moves
                ui.set_up(start)
                for move in moves:
                    queen = chess.Move(move.from_square, move.to_square, chess.QUEEN)
                    ui.play(queen if queen in ui.board.legal_moves else move, promotion=move.promotion or 5)
            return bool(seen.valid)

        for command in (PLAY, BACK, GO, HINT, TARGETS, DRAW):
            n = 1
            while (there := broken(command, ("e", n, quits))) is not None and n < 20:
                n += 1
                whole += there
                lost += not there
            ends = {PLAY: 122601, BACK: 60000, GO: 300000, HINT: 200000, TARGETS: 25000, DRAW: 200}[command]
            for moment in range(30, ends, ends // 23 + 1):
                lost += broken(command, ("c", moment, quits)) is False
        assert whole == 9 and lost > 80         # two events of PLAY and BACK each, three of GO, one of HINT and DRAW
        ui.set_up()                             # a refusal leaves the game whole, too
        assert ui.call(PLAY, ("e", 1, quits))[0] is None and ui.call(RESET)[0] == DONE
        ui.play("e2e4")
        broken(GO, ("t", 40, quits))
        ui.set_up()                             # and it plays as one that was never broken off
        again = ui.think(nodes=300)
        ui.set_up()
        assert ui.think(nodes=300).seen.score == again.seen.score
        ui.set_up("7k/8/6K1/8/8/8/8/R7 w - - 0 1")      # mate is told, but not yet that the game is over
        ui.write(from_=0, to=0x70, promotion=0)
        assert ui.call(PLAY, ("e", 1, quits))[0] is None and ui.call(RESET)[0] == DONE
        ui.board.push_uci("a1a8")
        ui.judge()
        assert ui.look().result == WHITE_WON
        ui.refused(GO, IS_OVER, depth=1)
        ui.back()


def test_reset_with_an_order_waiting_and_a_falling_score(image):
    def acts():
        if ui.look().trouble:
            assert ui.enter(MOVE_NOW) == DONE and ui.look().stopped
            return QUIT
        ui.ask("c", ui.now + 3000, acts)

    broken = 0
    with Table(image) as ui:
        for start in map(fen, POSITIONS[:200:9]):
            ui.set_up(start)
            ui.write(nodes=1500)
            broken += ui.call(HINT, ("c", 3000, acts))[0] is None
            assert ui.call(RESET)[0] == DONE and ui.look().stopped == ui.look().trouble == 0
    assert broken


def test_reset_after_a_break_among_the_captures_en_passant(image):
    """While these are looked for, two operands that nothing else writes have another value: see with_ep in moves.s."""
    def acts():
        if operands() != whole:
            return QUIT
        ui.ask("c", ui.now + 100, acts)

    def operands():
        return [ui.read(ui.names[name] + 1, 1) for name in ("last_rank_w", "last_rank_b")]

    with Table(image) as ui:
        whole = operands()
        ui.set_up("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1")
        assert ui.call(HINT, ("c", 100, acts))[0] is None and operands() != whole
        assert ui.call(RESET)[0] == DONE and operands() == whole
        ui.set_up("n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1")


def test_reset_at_every_step_where_callback_is_lent(image):
    """CALLBACK is the host's again, wherever the command was broken off. And RESET without need changes nothing."""
    seen = set()

    def acts():
        seen.add(ui.look().callback)
        return QUIT

    with Table(image) as ui:
        ui.set_up()
        said = ui.think(HINT, nodes=1).said
        begins, ends = said[0][1], said[-1][1]
        for moment in (*range(begins + 1, begins + 200, 2), *range(ends - 600, ends, 2)):
            ui.set_up()
            ui.write(callback=0x03C0)
            assert ui.call(HINT, ("c", moment, acts))[0] is None
            assert ui.call(RESET)[0] == DONE and ui.look().callback == 0x03C0
        assert len(seen) == 3                   # the host's, that of the core, and one half of each on the way
        ui.set_up()
        ui.play("e2e4")
        before = ui.memory(), ui.given()
        assert ui.call(RESET)[:2] == (DONE, []) and (ui.memory(), ui.given()) == before
        ui.back()


# ---- without ticks ----

def test_a_search_without_ticks_costs_nothing(image):
    """With the flag, and a hook, it is to the cycle the search without a hook. The events come, but for INFO."""
    more = set()
    with Table(image) as ui, Table(image, hook=False) as silent:
        for table in (ui, silent):
            table.write(flags=NO_TICK)
        for start in map(fen, POSITIONS[:90:15]):
            for limits in ({"nodes": 1}, {"nodes": 700}, {"depth": 3}):
                spent = []
                for table in (ui, silent):
                    table.set_up(start)
                    spent.append(table.think(HINT, **limits))
                assert [kind for kind, *_ in spent[0].said] == [THINKING, HINTED] and spent[0].ticks == 0
                assert vars(spent[0].seen).items() - {("hook", spent[0].seen.hook)} <= vars(spent[1].seen).items()
                more.add(spent[0].cycles - spent[1].cycles)
        assert len(more) == 1 and more.pop() < 100      # the two events
        ui.set_up()
        ui.play("e2e4")
        assert ui.think(nodes=50).ticks == 0
        assert ui.call(BACK)[2].ticks == 0
        ui.board.pop()
        begins = ui.think(HINT, ("e", 1, MOVE_NOW), depth=32, why=BY_MOVE_NOW).said[0][1]
        for order, why in ((MOVE_NOW, BY_MOVE_NOW), (CANCEL, BY_CANCEL)):
            for moment in (begins + 1, 3000, 77777, 400000):
                ui.set_up()
                assert ui.think(when=("c", moment, order), depth=32, why=why).answer[0] == DONE


def test_the_callback_of_the_host_without_ticks(image):
    """It is called as by the bare search, with all that is said of it there."""
    with Table(image) as ui:
        ui.set_up()
        free = ui.think(HINT, nodes=300, flags=NO_TICK).cycles
        for code, why in (("a90060", BY_NODES), ("a90160", BY_TIME)):   # lda #0 and rts, lda #1 and rts
            ui.say(f"bytes {code}")
            ui.write(callback=0x07FD)
            ui.set_up()
            assert ui.think(HINT, nodes=300, flags=0, why=BY_NODES).ticks > 300
            spent = ui.think(HINT, nodes=300, flags=NO_TICK, why=why)
            assert spent.ticks == 0 and (why == BY_TIME or spent.cycles > free + 10 * 300)
        ui.say("bytes a900a200a00060")                                      # a clock that stands still
        ui.write(callback=0x07F9)
        ui.think(HINT, nodes=300, jiffies=5, why=BY_NODES)


def test_an_interrupt_reads_a_report_whole(image):
    """Without ticks a UI looks for itself. If depth_done is not 0 in one interrupt, then best, score and nodes_done are
    of that iteration, at every instruction where they change; and from the event THINKING on it is of this search."""
    start = fen(POSITIONS[7])
    torn = 0
    with Table(image) as ui:
        reports = {}
        for depth in range(1, 5):
            ui.set_up(start)
            seen = ui.think(HINT, depth=depth, flags=NO_TICK).seen
            reports[depth] = seen.best, seen.score, seen.nodes_done

        def report():
            seen = ui.look()
            return seen.depth_done, (seen.best, seen.score, seen.nodes_done)

        reads = []

        def acts():
            reads.append((ui.now, *report()))
            if ui.moments:
                ui.ask(*ui.moments.pop(0), acts)

        ui.moments = [("c", at) for at in range(1000, 40000000, 5000)]          # where is the end of each iteration?
        ui.set_up(start)
        ui.think(HINT, ("e", 1, acts), depth=4)
        assert reads[0][1] == reads[1][1] == 0  # that of the search before is gone
        ends = [a[0] for a, b in zip(reads, reads[1:]) if a[1] != b[1]]
        assert len(ends) >= 3
        for _, depth, seen in reads:
            assert not depth or seen == reports[depth]
        for end in ends:                        # each instruction there
            reads.clear()
            ui.moments = [("c", at) for at in range(end + 1, end + 5400)]
            ui.set_up(start)
            ui.think(HINT, ("c", end, acts), depth=4)
            assert len({depth for _, depth, _ in reads}) >= 2
            for _, depth, seen in reads:
                assert not depth or seen == reports[depth]
                torn += not depth and seen not in reports.values()
        assert torn > 0                         # so the rule is needed


# ---- move now, cancel, and time ----

SLOW_ROOTS = ["1BQ1b3/PPPPPPPP/6K1/8/3n3r/r1n2RNB/pppppppp/1q1R1bNk b - - 0 1",
              "1Q1r1BnK/PPPPPPPP/R1N2rnb/3N3R/8/6k1/pppppppp/1bq1B3 w - - 0 1"]


def orders(ui, start, moments, command=GO, order=MOVE_NOW, flags=0):
    """The search of this position again and again, with the order at each of these cycles; the longest time from there
    to BESTMOVE, and that after the first legal move was known."""
    longest, after, late = 0, 0, 0
    for moment in moments:
        ui.set_up(start)
        ui.write(flags=flags)
        spent = ui.think(command, ("c", moment, order), depth=32)
        if spent.answer is None or spent.answer[0] == NOT_THINKING:
            late += 1
            continue
        assert spent.seen.why in ((BY_CANCEL,) if order == CANCEL else (BY_MOVE_NOW,) + (BY_BOOK,) * flags)
        said = next(at for kind, at, _ in spent.said if kind in (BESTMOVE, HINTED))
        longest = max(longest, said - moment)
        after = max(after, said - max(moment, spent.known))
    return longest, after, late


def test_move_now_at_any_moment(image):
    """From an interrupt: from the first cycle on, in the search of the first move, and when an iteration has ended. Always
    a legal move, which is played; or none is, after cancel."""
    with Table(image) as ui:
        ui.set_up()
        begins = ui.think(GO, ("e", 1, MOVE_NOW), depth=32).said[0][1]
        assert begins < 300
        for start in [None, fen(POSITIONS[7]), SLOW_ROOTS[0]]:
            moments = [begins + 1, begins + 40, *range(2500, 100000, 9973), *range(150000, 700000, 98765)]
            longest, after, late = orders(ui, start, moments)
            assert longest < 300000 and after <= 100000 and late == 0
            assert orders(ui, start, moments[::3], order=CANCEL)[2] == 0
            assert orders(ui, start, moments[1::3], command=HINT)[2] == 0
        # Before that the command has not begun to think: the order is refused, and not kept.
        for moment in (7, 20, 60):
            ui.set_up()
            spent = ui.think(GO, ("c", moment, MOVE_NOW), nodes=30)
            assert spent.answer[0] == NOT_THINKING and spent.seen.why == BY_NODES


def test_orders_at_every_step_of_the_edges(image):
    """Between any two instructions in the beginning and at the end of the command: taken or refused, never lost and
    never left over. core_sim looks at the last after each command."""
    with Table(image) as ui:
        for order, why in ((MOVE_NOW, BY_MOVE_NOW), (CANCEL, BY_CANCEL)):
            answers = []
            for step in range(1, 130):
                ui.set_up()
                spent = ui.think(HINT, ("s", step, order), nodes=2)
                answers.append(spent.answer[0])
                assert spent.answer[0] == NOT_THINKING or spent.seen.why == why
            first = answers.index(DONE)
            assert 5 < first < 100 and answers == [NOT_THINKING] * first + [DONE] * (129 - first)
        ui.set_up()
        spent = ui.think(HINT, nodes=2)
        end = spent.said[-1][1]
        seen = set()
        for moment in range(end - 260, end + 40, 2):
            ui.set_up()
            spent = ui.think(HINT, ("c", moment, MOVE_NOW), nodes=2)
            seen.add((spent.answer[0], spent.seen.why))
        assert seen == {(DONE, BY_MOVE_NOW), (DONE, BY_NODES), (NOT_THINKING, BY_NODES)} or \
            seen == {(DONE, BY_MOVE_NOW), (NOT_THINKING, BY_NODES)}, seen


def test_the_book_answers_and_can_be_ended(with_book):
    with Table(with_book) as ui:
        ui.set_up()
        ui.write(flags=1)
        spent = ui.think(depth=32, why=BY_BOOK)
        assert spent.seen.nodes_done == spent.seen.score == 0
        begins, end = spent.said[0][1], spent.said[-3][1]
        assert end < 40000
        assert orders(ui, None, range(begins + 1, end - 300, 1500), flags=1)[2] == 0
        assert orders(ui, None, range(begins + 1, end - 300, 1500), order=CANCEL, flags=1)[2] == 0
        assert orders(ui, fen(POSITIONS[7]), range(begins + 1, 40000, 3000), flags=1)[2] == 0


def test_why_a_search_ends(image):
    with Table(image) as ui:
        ui.set_up()
        assert ui.think(nodes=50, why=BY_NODES).seen.nodes_done == 50
        assert ui.think(depth=2, why=BY_DEPTH).seen.depth_done == 2
        assert ui.think(jiffies=20, depth=32, why=BY_TIME).cycles < 20 * 17045 + 200000
        ui.think(depth=32, when=("t", 200, 0), why=BY_TIME)     # the hook's answer to a tick
        ui.think(nodes=1, why=BY_NODES)
        ui.set_up("4k3/8/8/8/8/8/8/R3K3 w - - 99 80")           # every move draws, so a search gets as deep as it can
        assert ui.think(HINT, depth=0, why=BY_DEPTH).seen.depth_done == 32
        assert ui.think(depth=40, why=BY_DEPTH).seen.depth_done == 32
        ui.set_up("7k/8/5K2/6Q1/8/8/8/8 w - - 0 1")             # mates in one
        ui.think(depth=3, why=BY_DEPTH)


def test_a_limit_taken_away_in_the_event_thinking(image):
    """Without ticks the search then has none, and is refused as if go had been told so."""
    with Table(image) as ui:
        ui.set_up()
        before = ui.memory()
        for command in (GO, HINT):
            ui.write(depth=1, flags=NO_TICK)
            status, said, _ = ui.call(command, ("e", 1, lambda: ui.write(depth=0)))
            assert status == NO_LIMIT and [kind for kind, *_ in said] == [THINKING, REFUSED]
            assert ui.memory() == before
        ui.think(depth=1)


def test_what_a_hint_leaves(image):
    """Everything: see Table.think. And the game goes on, with its repetition: here the position comes for the third time
    after two hints."""
    with Table(image) as ui:
        ui.set_up()
        for n, move in enumerate(shuffles(2)):
            if n in (4, 7):
                ui.think(HINT, nodes=100, why=BY_NODES)
            ui.play(move)
        assert ui.over == (DRAWN, REPEATED)


# ---- the play is the same ----

def test_a_hook_changes_nothing_in_the_play(image):
    """GO with a hook, GO without one, search of version 1, and the model: same move, score, nodes and depth."""
    lines = ["fen " + fen(line) for line in [*POSITIONS[:60:12], *RARE_LINES[::9]]]     # as a game that begins there
    asked = ask([MODEL], [line for p in lines for line in ("new", f"position {p}", "go nodes 300")])
    with Table(image) as ui, Table(image, hook=False) as silent:
        for line, answer in zip(lines, asked):
            for table in (ui, silent):
                table.set_up(fen(line))
                seen = table.think(nodes=300).seen
                assert answer.startswith(f"move {uci_of(seen)} score {seen.score} nodes {seen.nodes_done} depth {seen.depth_done}")


def uci_of(seen):
    names = [chess.square_name(at & 7 | at >> 1 & 56) for at in (seen.from_, seen.to)]
    return "".join(names) + " pnbrqk"[seen.promotion].strip()


def test_info_is_what_an_iteration_and_a_better_move_make_of_it(image):
    """The first with a depth has the move, score and nodes of the model's search to that depth; every other has another
    move than the one before. trouble is as the search has it, also when the event has written the rest."""
    troubles = others = same_piece = 0
    with Table(image) as ui:
        for start in map(fen, POSITIONS[:200:9]):
            ui.set_up(start)
            if ui.over:
                continue
            spent = ui.think(HINT, nodes=1500)
            depths = range(1, spent.seen.depth_done + 1)
            asked = ask([MODEL], [line for d in depths for line in ("new", f"position fen {start}", f"go nodes 0 depth {d}")])
            infos = [seen for kind, _, seen in spent.said if kind == INFO]
            for depth, answer in zip(depths, asked):
                seen = next(seen for seen in infos if seen.depth_done == depth)
                assert answer.startswith(f"move {uci_of(seen)} score {seen.score} nodes {seen.nodes_done} depth {depth}")
            said = [(seen.depth_done, seen.best) for seen in infos]
            assert all(a != b and a[0] <= b[0] <= a[0] + 1 for a, b in zip(said, said[1:]))
            others += sum(a[0] == b[0] for a, b in zip(said, said[1:]))
            same_piece += sum(a[0] == b[0] and a[1] & 0xFF == b[1] & 0xFF for a, b in zip(said, said[1:]))
            troubles += sum(seen.trouble != 0 for seen in infos)
        assert others > 20 and troubles > 0 and same_piece > 0
        single = 0
        for nodes in (1, 2, 3, 5, 8, 12):       # a search says the same again: nothing is left of what was said before
            heard = []
            for _ in range(2):
                ui.set_up()
                heard.append([(kind, seen.best) for kind, _, seen in ui.think(HINT, nodes=nodes).said if kind == INFO])
            assert heard[0] == heard[1]
            single += len(heard[0]) == 1
        assert single > 0


# ---- the example of the document ----

class Core:
    """The parameter block, as the example has it. In the hook it is that of the event."""

    def __init__(self, ui):
        self.__dict__.update(ui=ui, seen=None)

    def __getattr__(self, name):
        return getattr(self.seen or self.ui.look(), name)

    def __setattr__(self, name, value):
        self.ui.write(**{name: value})


class Example(Machine):
    """Plays by the code in EMBEDDING.md, word for word, with an interrupt every 17,045 cycles while a command runs."""

    def __init__(self, image, turns, **own):
        """turns: what wait returns, one after the other; the program ends with them."""
        super().__init__(image)
        self.heard, self.turns, self.pressed, self.phase = [], iter(turns), None, 0
        text = (ROOT / "docs/EMBEDDING.md").read_text()
        text = text[text.index("def interrupt():"):]
        text = text[:text.index("```")].replace("core.from", "core.from_")
        self.core, self.own = Core(self), SimpleNamespace(**{"now": 0, "player": {0: 1, 8: 1}, "level": {}, **own})
        hook = self.look().hook
        self.names_there = dict(
            core=self.core, ui=self.own, LOG=self.look().log, START={0: 9, 8: 9}, NONE=NONE, NEW=1, COMPUTER=1, HINT=HINT,
            WHICH_PIECE=WHICH_PIECE, TURN=TURN, POSITION=POSITION, GAMEOVER=GAMEOVER, key=self.key, show=lambda event: None,
            wait=self.wait, ask_which=lambda: 5, move_now=lambda: self.enter(MOVE_NOW), cancel=lambda: self.enter(CANCEL),
            new_game=self.runs(NEW_GAME), play=self.runs(PLAY), back=self.runs(BACK), go=self.runs(GO), hint=self.runs(HINT),
            flag=self.runs(FLAG), FLAG=2)
        exec(text, self.names_there)
        self.hook, self.names_there["hook"] = self.names_there["hook"], hook

    def key(self):
        pressed, self.pressed = self.pressed, None
        return pressed

    def wait(self):
        for turn in self.turns:
            return turn
        raise EOFError

    def play(self):
        with pytest.raises(EOFError):
            self.names_there["main"]()

    def runs(self, command):
        def run():
            phase, self.phase = self.phase or 9000, 0
            status, said, spent = self.call(command, ("c", phase, self.interrupt))
            self.after(command, said)
            return status
        return run

    def interrupt(self):
        self.presses()
        self.names_there["interrupt"]()
        self.ask("c", self.now + 17045, self.interrupt)

    def presses(self):
        """The player, in an interrupt."""

    def hears(self, kind, at, seen):
        self.heard.append((kind, at, seen))
        self.core.__dict__["seen"] = seen
        self.hook(kind)
        self.core.__dict__["seen"] = None

    def after(self, command, said):
        """command has returned."""


def test_the_example_with_move_now_in_the_first_cycles_of_go(image):
    """The key comes at each moment of the beginning, also where move_now is told that it is too early: that move is
    played soon, and the wish ends no other search."""
    answers = set()

    class Game(Example):
        searches, done = 0, False

        def presses(self):
            if len(self.heard) >= 2 and not self.done:
                self.pressed, self.done = "move now", True      # new_game has said its two

        def enter(self, command):
            answer = super().enter(command)
            answers.add(answer)
            return answer

        def after(self, command, said):
            self.phase = first if command == NEW_GAME else 0
            if command == GO:
                self.searches += 1
                self.own.level = {0: (50, 0, 0), 8: (50, 0, 0)}
                self.own.now = 1                # an old key
                if self.searches == 4:
                    self.own.player = {0: 0, 8: 0}

    for first in range(7, 330, 9):
        with Game(image, [], level={0: (0, 32, 0)}) as game:
            game.play()
            searches = [(kind, at, seen) for kind, at, seen in game.heard if kind == BESTMOVE]
            assert [seen.why for _, _, seen in searches] == [BY_MOVE_NOW] + [BY_NODES] * 3 and game.look().number == 4
            assert searches[0][1] < 500000
    assert answers == {DONE, NOT_THINKING}


def test_the_example_when_a_clock_falls(image):
    """At any moment of a search, also between its end and the event turn: the side that thought has lost, or has mated."""
    with Table(image) as ui:
        ui.set_up()
        said = ui.think(nodes=60).said
        ends, turn = said[-3][1], said[-1][1]
    results = []
    for moment in (*range(ends - 60000, ends, 15000), *range(ends - 300, turn, 2500), turn - 20):
        class Game(Example):
            def after(self, command, said):
                self.phase = moment

            def presses(self):
                if len(self.heard) > 2:
                    self.own.clock = {0: 0, 8: 9}
        with Game(image, [], player={0: 1, 8: 0}, level={0: (60, 0, 0)}) as game:
            game.play()
            seen = game.look()
            assert (seen.result, seen.game_state) == (BLACK_WON, FLAG_FELL)
            results.append(seen.number)
    assert set(results) == {0, 1}               # before the move, and after it


def test_the_rest_of_the_example(image):
    """A person against the computer: moves, which piece, a hint, back, and a new game in the middle of a search."""
    class Game(Example):
        def presses(self):
            if self.heard and self.heard[-1][0] == THINKING and self.look().number == 3 and not self.done:
                self.done, self.pressed = True, "new game"

    def turns():
        yield "hint"
        yield "back"                            # nothing to take back: refused, and no harm
        for own.move in ((0x14, 0x34), (0x06, 0x25)):
            yield "move"
        own.player = {0: 0, 8: 0}
        assert game.look().number == 0          # the new game has come
        own.move = 0x14, 0x34
        yield "move"

    with Game(image, turns(), player={0: 0, 8: 1}, level={0: (60, 0, 0), 8: (400, 0, 0), HINT: (60, 0, 0)}) as game:
        game.done, own = False, game.own
        game.play()
        kinds = [kind for kind, *_ in game.heard if kind not in (INFO, TURN)]
        assert kinds == [POSITION, THINKING, HINTED, REFUSED, REFUSED, MOVED, THINKING, BESTMOVE, MOVED, MOVED, THINKING,
                         BESTMOVE, POSITION, MOVED]
        assert game.look().number == 1


# ---- who plays: nobody asks ----

def test_human_against_human(image, tmp_path):
    """The core is only the referee: a game of random moves with take backs, and no search ever runs. So the image needs
    no table of positions."""
    made = make("image", "build/6502/core_sim-tt0", f"IMAGE={tmp_path}", "TT_KB=0")
    assert made.returncode == 0, made.stdout + made.stderr
    chance = Random(7)
    with Table(tmp_path / "core", program="core_sim-tt0") as ui:
        ui.set_up()
        for _ in range(120):
            if ui.over:
                break
            if ui.board.move_stack and chance.random() < .1:
                ui.back()
                ui.back() if ui.board.move_stack else None
            ui.play(chance.choice(sorted(ui.board.legal_moves, key=str)))
            assert ui.look().why == 0 == ui.look().nodes_done


def test_computer_against_computer(image):
    """A level for each side, given with each GO; and in the middle of it move now, cancel and take back."""
    with Table(image) as ui:
        ui.set_up("8/5pk1/8/8/8/8/1K1P1R2/8 w - - 0 1")
        for n in range(60):
            level = {"depth": 1} if n % 2 else {"nodes": 60}
            if n == 6:
                ui.think(when=("t", 50, MOVE_NOW), why=BY_MOVE_NOW, depth=32)
            elif n == 9:
                ui.think(when=("t", 50, CANCEL), why=BY_CANCEL, depth=32)
                ui.think(**level)
            elif n == 12:
                ui.back()
                ui.back()
                ui.think(**level)
            else:
                ui.think(**level)
            if ui.over:
                break
        assert n > 12


def test_computer_against_human_and_the_sides_are_swapped(image):
    chance = Random(3)
    with Table(image) as ui:
        for computer in (chess.WHITE, chess.BLACK):
            ui.set_up()
            for n in range(24):
                if n == 11:
                    computer = not computer
                if ui.board.turn == computer:
                    ui.think(nodes=40)
                else:
                    ui.play(chance.choice(sorted(ui.board.legal_moves, key=str)))


# ---- two machines ----

def test_two_machines_play_over_a_line(image, tmp_path):
    """Each has a core of its own, at other addresses, with another table, one with the book. All that goes over the line
    are the 9 bytes from `from` on, as MOVED has them. The other core judges the move like any, and the number and the
    check value tell both that they mean the same position. Then the line is lost, one of them begins again, and has the
    game back from the moves of the other's log."""
    far = tmp_path / "far"
    made = make("image", f"IMAGE={far}", "BASE=0x1000", "WORK=0x7800", "TT=0xC000", "TT_KB=2", "ZP=0x90", "BOOK=1")
    assert made.returncode == 0, made.stdout + made.stderr

    def receive(ui, wire):
        """What a UI does with nine bytes."""
        ui.say(f"block 2f {wire[:3].hex()}")
        status, said, _ = ui.call(PLAY)
        return status, said

    with Table(image) as one, Table(far / "core", program="core_sim-tt2") as two:
        for ui in (one, two):
            ui.set_up()
        assert one.look().check == two.look().check
        sides = {chess.WHITE: (one, two), chess.BLACK: (two, one)}
        for n in range(40):
            here, there = sides[one.board.turn]
            wire = here.think(nodes=30 + n).said[-2][2].wire
            assert len(wire) == 9
            # A line that lies: illegal moves, and a square that is none. Nothing changes there.
            before = there.memory()
            for false in (bytes([wire[1], wire[0], 0]), bytes([wire[0], wire[0], 0]), bytes([wire[0], wire[1] | 0x80, 0])):
                assert receive(there, false)[0] == BAD_MOVE and there.memory() == before
            status, said = receive(there, wire)
            assert status == DONE
            there.moved(said, here.board.peek())
            assert there.look().wire[3:] == wire[3:] and said[-2][2].wire == wire
            assert one.board == two.board
            if one.over:
                break
        assert n > 20
        log = one.moves_of_log()
        two.set_up()                            # the line comes back: a new core gets the moves
        for move in log:
            two.play(move)
        assert two.look().check == one.look().check and two.look().number == one.look().number


def test_the_check_value_tells_positions_apart(image):
    """Equal by whatever way the position came, and another for another side, castling right, en passant square or piece."""
    with Table(image) as ui:
        def after(moves, fen=None):
            ui.set_up(fen)
            for move in moves.split():
                ui.play(move)
            return ui.look().check
        assert after("g1f3 g8f6 b1c3") == after("b1c3 g8f6 g1f3")
        fens = ["r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 1",
                "r3k2r/8/8/8/8/8/8/R3K2R w Qkq - 0 1", "r3k2r/8/8/8/8/8/8/R3K2R w KQk - 0 1",
                "r3k2r/8/8/8/8/8/8/R3K1R1 w Qkq - 0 1", "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", "4k3/8/8/3pP3/8/8/8/4K3 w - - 0 1"]
        assert len({after("", fen) for fen in fens}) == len(fens)


# ---- the names for a host ----

sys.path.insert(0, str(ROOT / "tools"))
import headers  # noqa: E402

HEADER = ROOT / "src/include/caissa_core.h"
# Where the header has another name than layout.inc, or than the table in game.s.
LAYOUT = {"USE_BOOK": None, "MATE": None, "ROOK": None, "BISHOP": None, "KNIGHT": None, "CHECK": "CHECKED", "P": "PAWN", "N": "KNIGHT",
          "B": "BISHOP", "R": "ROOK", "Q": "QUEEN", "K": "KING", "WHY_DEPTH": "DEPTH_REACHED", "WHY_NODES": "NODES_SEARCHED",
          "WHY_TIME": "TIME_UP", "WHY_MOVE_NOW": "MOVE_NOW", "WHY_BOOK": "FROM_BOOK", "WHY_CANCEL": "CANCELLED",
          "EVENT_MOVE": "MOVED", "EVENT_UNMOVE": "UNMOVED", "EVENT_POSITION": "POSITION_SET", "init": "init", "make": "make_move",
          "take_back": "replay", "legal": "state", "version": "version"}


def test_the_header_has_the_numbers_of_the_core(image):
    """Every one of them: constants and fields as layout.inc has them, entries as the two tables jump."""
    names, data = symbols(image), (BUILD / "core.bin").read_bytes()
    count = 0
    for name, value, address in headers.names(HEADER.read_text()):
        name = name.partition("_")[2]
        if address and name != "version" and not 0x40 <= value < 0x80:
            assert data[value] == 0x4C
            assert int.from_bytes(data[value + 1:value + 3], "little") == names[LAYOUT.get(name, name)], name
        else:
            layout = LAYOUT.get(name, name.removeprefix("EVENT_").upper())
            if layout is None:
                continue
            assert value == names[layout] - address * names["image_start"], name
        count += 1
    assert count == 114


SOURCE = """
 jsr caissa_go
 lda caissa_text
 cmp #CAISSA_EVENT_REFUSED
 ldx #CAISSA_NONE
"""


@pytest.mark.parametrize("file, assembler, head", [
    ("caissa.a", "acme", '!to "out", plain\n* = $1000\nCAISSA_BASE = $3000\n!source "caissa.a"'),
    ("caissa.inc", "ca65", '.org $1000\nCAISSA_BASE = $3000\n.include "caissa.inc"'),
    ("caissa.asm", "java", '* = $1000\n.const CAISSA_BASE = $3000\n#import "caissa.asm"')],
    ids=("acme", "ca65", "kickassembler"))
def test_the_includes_for_assemblers(file, assembler, head, tmp_path):
    subprocess.run([sys.executable, ROOT / "tools/headers.py", HEADER, tmp_path], check=True)
    # The same in all three, whoever assembles them.
    text = (tmp_path / file).read_text()
    for name, value, address in headers.names(HEADER.read_text()):
        assert f"{name} = {'CAISSA_BASE + ' * address}${value:0{4 if address else 2}x}\n" in text
    jar = os.environ.get("KICKASS", "")
    if not shutil.which(assembler) or (assembler == "java" and not jar):
        pytest.skip(f"{assembler} is not here" if assembler != "java" else "KICKASS= is the path of KickAss.jar")
    (tmp_path / "host.s").write_text(head + SOURCE)
    if assembler == "ca65":
        (tmp_path / "flat").write_text("MEMORY { M: start = 0, size = $10000, file = %O; } SEGMENTS { CODE: load = M; }")
        commands = [["ca65", "host.s", "-o", "host.o"], ["ld65", "-C", "flat", "host.o", "-o", "out"]]
    else:
        commands = [["acme", "host.s"] if assembler == "acme" else ["java", "-jar", jar, "host.s", "-binfile", "-o", "out"]]
    for command in commands:
        done = subprocess.run(command, cwd=tmp_path, capture_output=True, text=True)
        assert done.returncode == 0, done.stdout + done.stderr
    assert (tmp_path / "out").read_bytes().hex() == "200f88" + "ad7830" + "c914" + "a2ff"
