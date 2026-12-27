"""The game of examples/chess as its player meets it: keys are typed, the screen is read, and python-chess says what has to
be on it. Here in the simulator, with as much of a C64 as the game needs; tests/vice_chess.py plays the same in VICE."""
import ctypes
import os
import random
import re
import subprocess

import chess
import pytest

from test_shadow import BUILD, ROOT, make

PROGRAM = BUILD / "chess.prg"
BLOCK = 0x2040                          # the parameter block of the engine
SCREEN, COLOURS, CLOCK, QUEUE = 0x0400, 0xD800, 0xA0, 0xC6
STATE, MESSAGE, PROMPT = 19, 20, 21     # rows
PANEL = 27                              # column
PLAYER, LEVEL, LAST, BEST = {chess.WHITE: 4, chess.BLACK: 6}, 8, 11, 14
HINT, WHITE, BLACK, COMPUTER_LEVEL, BACK, RESIGN, NEW = map(chr, range(0x85, 0x8C))      # F1 F3 F5 F7 F2 F4 F6
READY = "MOVE (LIKE E2E4, THEN RETURN):"
SURE = "SURE? F6 AGAIN FOR A NEW GAME"
DELETE = "\x14"
LEVELS = 1, 5, 15, 30, 60, 120          # seconds
SECOND = 985_248                        # cycles


class Sim:
    """It stands still but in these calls, as VICE does in its monitor."""

    def __init__(self, library):
        self.library = library
        self.library.memory.restype = ctypes.POINTER(ctypes.c_uint8 * 65536)
        self.memory = self.library.memory().contents
        program = PROGRAM.read_bytes()
        ctypes.memset(self.memory, 0xAA, 65536)
        ctypes.memset(self.memory, 0, 0x100)
        at = int.from_bytes(program[:2], "little")
        self.memory[QUEUE] = 0
        ctypes.memmove(ctypes.byref(self.memory, at), program[2:], len(program) - 2)
        assert at == 0x0801
        self.library.start(int(re.search(rb"\x9e *(\d+)", program[:20])[1]))

    def read(self, address, count):
        return bytes(self.memory[address:address + count])

    def type(self, keys):
        for key in keys:
            while self.memory[QUEUE] >= 10:
                self.go_on()
            self.memory[0x0277 + self.memory[QUEUE]] = ord(key)
            self.memory[QUEUE] += 1

    def go_on(self):
        self.library.run(0, ctypes.c_uint64(20_000))

    def until_drawn(self, seconds=20):
        """To the end of the line that says who is to move or has won: the last that a move changes."""
        assert self.library.run(SCREEN + 40 * STATE + 39, ctypes.c_uint64(seconds * SECOND)), "nothing happens"


class Game:
    """What the player knows, the board of python-chess, and what the screen says of it."""

    def __init__(self, machine):
        self.machine, self.board = machine, chess.Board()
        self.players = {chess.WHITE: "HUMAN", chess.BLACK: "COMPUTER"}
        self.taken_back = self.resigned = None
        self.wait(lambda: "WHITE TO MOVE" in self.look()[STATE], "the first screen")
        self.agree()

    def look(self):
        screen = self.machine.read(SCREEN, 1000)
        return ["".join(chr(c + 64 if c < 32 else c) for c in (b & 0x3F for b in screen[n:n + 40]))
                for n in range(0, 1000, 40)]

    def panel(self, row):
        return self.look()[row][PANEL:].strip()

    def shown_board(self):
        """The pieces as the player sees them: a letter, white or black, on a light or a dark square."""
        screen, colours = self.machine.read(SCREEN, 1000), self.machine.read(COLOURS, 1000)
        pieces = {}
        for square in chess.SQUARES:
            file, rank = chess.square_file(square), chess.square_rank(square)
            cells = [40 * (row + 1 + 2 * (7 - rank)) + 2 + 3 * file + column for row in (0, 1) for column in range(3)]
            shades = {screen[cell] >> 6 for cell in cells}
            assert shades == {1 if (file + rank) % 2 else 2}, f"{chess.square_name(square)} has the shades {shades}"
            letters = [(chr(64 + (screen[cell] & 0x3F)), colours[cell] & 15) for cell in cells if screen[cell] & 0x3F != 32]
            assert len(letters) <= 1
            for letter, colour in letters:
                pieces[square] = chess.Piece(chess.PIECE_SYMBOLS.index(letter.lower()), {1: True, 0: False}[colour])
        return pieces

    def state(self):
        board = self.board
        if self.resigned is not None:
            return f"{'BLACK' if self.resigned else 'WHITE'} WINS: {'WHITE' if self.resigned else 'BLACK'} RESIGNS"
        side, other = ("WHITE", "BLACK") if board.turn else ("BLACK", "WHITE")
        if board.is_checkmate():
            return f"{other} WINS: CHECKMATE"
        for draw, name in ((board.is_stalemate(), "STALEMATE"), (board.is_insufficient_material(), "NOBODY CAN MATE"),
                           (board.is_repetition(3), "POSITION THREE TIMES"),
                           (board.halfmove_clock >= 100, "FIFTY MOVES, NO PROGRESS")):
            if draw:
                return f"DRAW: {name}"
        return f"{side} TO MOVE" + ": CHECK!" * board.is_check()

    def over(self):
        return "TO MOVE" not in self.state()

    def agree(self):
        """Everything on the screen is what python-chess says."""
        screen = self.look()
        assert self.shown_board() == self.board.piece_map(), "\n".join([str(self.board), *screen])
        assert screen[STATE].strip() == self.state(), "\n".join(screen)
        for side, row in PLAYER.items():
            assert self.panel(row) == self.players[side]
        last = ""
        if self.taken_back:
            last = self.taken_back.uci().upper()
        elif self.board.move_stack:
            n = len(self.board.move_stack) - 1
            last = f"{n // 2 + 1}.{'..' * (n % 2)}{self.board.peek().uci().upper()}"
        assert (self.panel(LAST - 1), self.panel(LAST)) == ("TAKEN BACK" if self.taken_back else "LAST MOVE", last)

    def wait(self, true, what):
        for _ in range(2000):
            if true():
                return
            self.machine.go_on()
        raise AssertionError(f"{what} does not come:\n" + "\n".join(self.look()))

    def message(self, text):
        self.wait(lambda: self.look()[MESSAGE].strip() == text, text)

    def prompt(self, text):
        self.wait(lambda: self.look()[PROMPT].strip() == text, text)

    def picture(self, name):
        """VICE takes one here."""

    def moved(self, move):
        self.board.push(move)
        self.taken_back = None
        self.agree()

    def move(self, move):
        """One of a human."""
        move = move if isinstance(move, chess.Move) else self.board.parse_san(move)
        self.machine.type(move.uci().upper() + "\r")
        self.machine.until_drawn()
        self.moved(move)

    def moves(self, text):
        for move in text.split():
            self.move(move)

    def computer_moves(self, seconds=20):
        self.machine.until_drawn(seconds)
        move = chess.Move.from_uci(self.panel(LAST).rpartition(".")[2].lower())
        assert move in self.board.legal_moves, f"{move} is not legal:\n{self.board}"
        self.moved(move)

    def back(self, count=1):
        self.machine.type(BACK)
        for _ in range(count):
            self.machine.until_drawn()
            self.taken_back, self.resigned = self.board.pop(), None
            self.agree()
            assert not self.best()

    def resign(self, loser):
        self.machine.type(RESIGN)
        self.machine.until_drawn()
        self.resigned = loser
        self.agree()

    def not_resigned(self):
        """Take back, after resigning: only that. The engine takes the last move back with it, and the game plays it again."""
        self.machine.type(BACK)
        self.machine.until_drawn()
        self.machine.until_drawn()
        self.resigned = None
        self.agree()

    def best(self):
        """What the panel says of the best move: nothing, or a title, the move, its score and the depth."""
        return [line for row in range(BEST - 1, BEST + 3) if (line := self.panel(row))]

    def change(self, side):
        """Human or computer. A computer that is to move begins at once, and then nobody looks before it has moved."""
        self.players[side] = "HUMAN" if self.players[side] == "COMPUTER" else "COMPUTER"
        self.machine.type(WHITE if side else BLACK)
        if side == self.board.turn and self.players[side] == "COMPUTER":
            return
        self.wait(lambda: self.panel(PLAYER[side]) == self.players[side], self.players[side])

    def two_people(self):
        self.change(chess.BLACK)

    def level(self, seconds):
        while (shown := self.panel(LEVEL)) != text_of_level(seconds):
            self.machine.type(COMPUTER_LEVEL)
            self.wait(lambda: self.panel(LEVEL) != shown, "another level")

    def new(self):
        """It asks if a game is under way."""
        self.machine.type(NEW)
        if self.board.move_stack and not self.over():
            self.message(SURE)
            self.agree()
            self.machine.type(NEW)
        self.machine.until_drawn()
        self.board, self.taken_back, self.resigned = chess.Board(), None, None
        self.agree()
        assert not self.best()

    def new_is_sure(self):
        self.machine.type(NEW)
        self.machine.until_drawn()
        self.board = chess.Board()
        self.agree()

    def jiffies(self):
        return int.from_bytes(self.machine.read(CLOCK, 3), "big")


def text_of_level(seconds):
    return f"{seconds} SECOND" + "S" * (seconds != 1)


def test_white_mates(game):
    game.two_people()
    game.picture("start")
    game.moves("e4 e5 Bc4 Nc6 Qh5 Nf6 Qxf7#")
    assert game.state() == "WHITE WINS: CHECKMATE"
    game.picture("mate")
    game.machine.type("A7A6\r")                         # nothing goes on but a new game, or taking back
    game.message("THE GAME IS OVER")
    game.agree()
    game.back()
    game.moves("Qxe5+ Nxe5")


def test_black_mates(game):
    game.two_people()
    game.moves("f3 e5 g4 Qh4#")
    assert game.state() == "BLACK WINS: CHECKMATE"
    game.new()
    game.moves("e4")


def test_castling_both_ways_and_back(game):
    game.two_people()
    game.moves("e4 e5 Nf3 Nf6 Be2 Be7 O-O O-O")
    game.back()
    game.back()
    game.new()
    game.moves("d4 d5 Nc3 Nc6 Bf4 Bf5 Qd2 Qd7 O-O-O O-O-O")
    game.back()
    game.back()
    game.moves("O-O-O")


def test_en_passant_of_both_and_back(game):
    game.two_people()
    game.moves("e4 a6 e5 d5 exd6")
    game.back()
    game.moves("exd6 a5 h3 a4 b4 axb3")
    game.back()
    game.moves("axb3 axb3")


PROMOTES = "a4 b5 axb5 a6 bxa6 h5 a7 h4 g3 hxg3 Nf3 gxh2 Ng1 Bb7"      # White on a7, Black on h2


@pytest.mark.parametrize("piece", "qrbn")
def test_each_promotion_and_back(game, piece):
    game.two_people()
    game.moves(PROMOTES)
    white, black = f"a7b8{piece}", f"h2g1{piece}"
    game.machine.type("A7B8\r")                         # the game asks for the piece
    game.message("WHICH PIECE? ADD Q, R, B OR N")
    game.agree()
    game.picture("promotion")
    game.machine.type(piece.upper() + "\r")
    game.machine.until_drawn()
    game.moved(chess.Move.from_uci(white))
    game.back()
    game.move(chess.Move.from_uci(white))
    game.move(chess.Move.from_uci(black))
    game.back()
    game.back()
    game.moves("axb8=N hxg1=Q")


def test_stalemate(game):
    game.two_people()
    game.moves("e3 a5 Qh5 Ra6 Qxa5 h5 h4 Rah6 Qxc7 f6 Qxd7+ Kf7 Qxb7 Qd3 Qxb8 Qh7 Qxc8 Kg6 Qe6")
    assert game.state() == "DRAW: STALEMATE"


def test_the_same_position_three_times(game):
    game.two_people()
    game.moves("Nf3 Nf6 Ng1 Ng8 Nf3 Nf6 Ng1 Ng8")
    assert game.state() == "DRAW: POSITION THREE TIMES"


def without_progress():
    """100 half-moves without a capture or a pawn, after two that let the pieces out; no position three times."""
    chance, board = random.Random(1), chess.Board()
    board.push_san("e4")
    board.push_san("e5")
    while board.halfmove_clock < 100:
        board.push(chance.choice([m for m in board.legal_moves if not board.is_zeroing(m)]))
        if board.is_repetition(3) or not any(board.legal_moves):
            board.pop()
    return board.move_stack


def until_nobody_can_mate():
    """A short game in which all is captured."""
    def play(seed):
        chance, board = random.Random(seed), chess.Board()
        while not board.is_insufficient_material():
            moves = list(board.legal_moves)
            board.push(chance.choice([m for m in moves if board.is_capture(m)] or moves))
            if len(board.move_stack) > 300 or board.halfmove_clock >= 100 or board.is_repetition(3) or not any(board.legal_moves):
                return [None] * 999
        return board.move_stack
    return min(map(play, range(100)), key=len)


@pytest.mark.parametrize("moves, end", [(without_progress, "FIFTY MOVES, NO PROGRESS"), (until_nobody_can_mate, "NOBODY CAN MATE")])
def test_the_other_draws(game, moves, end):
    game.two_people()
    for move in moves():
        game.move(move)
    assert game.state() == f"DRAW: {end}"
    shown = game.panel(LEVEL)
    game.machine.type(BACK + COMPUTER_LEVEL + "G1F3\r") # all but the first come while the engine plays the game again
    game.machine.until_drawn()
    game.taken_back = game.board.pop()
    game.agree()
    game.wait(lambda: game.panel(LEVEL) != shown, "another level")
    game.prompt(READY)                                  # and the move was not for this position
    game.agree()


def test_what_is_refused(game):
    game.two_people()
    for typed, said in (("E2E5", "E2E5 IS NOT A LEGAL MOVE"), ("E7E5", "E7E5 IS NOT A LEGAL MOVE"), ("NF3", "NF3 IS NO MOVE. TYPE E2E4 OR E7E8Q"),
                        ("E9", "E9 IS NO MOVE. TYPE E2E4 OR E7E8Q")):
        game.machine.type(typed + "\r")
        game.message(said)
        game.agree()
    game.machine.type(BACK)
    game.message("CANNOT TAKE BACK")
    game.machine.type("\r " + DELETE)                      # nothing to enter or to rub out
    game.machine.type("E2E5" + DELETE + "4\r")             # the last one was wrong
    game.machine.until_drawn()
    game.moved(chess.Move.from_uci("e2e4"))
    game.machine.type("\xc5\xb7" + "E5\r")             # with SHIFT
    game.machine.until_drawn()
    game.moved(chess.Move.from_uci("e7e5"))


def test_a_command_on_a_half_typed_line(game):
    game.two_people()
    game.moves(PROMOTES)
    game.machine.type("A7B8\r")
    game.message("WHICH PIECE? ADD Q, R, B OR N")
    game.back()
    game.prompt(READY)
    game.machine.type("E2")
    game.prompt(READY + " E2")
    game.new()
    game.prompt(READY)


def test_a_new_game_only_if_one_is_sure(game):
    game.two_people()
    game.move("e4")
    game.machine.type(NEW)
    game.message(SURE)
    game.machine.type("E7")                             # so not
    game.message("")
    game.machine.type("E5\r" + NEW)
    game.machine.until_drawn()
    game.moved(chess.Move.from_uci("e7e5"))
    game.message(SURE)                                  # it asks again
    game.agree()
    game.machine.type(COMPUTER_LEVEL + NEW)
    game.message(SURE)
    game.agree()
    game.new_is_sure()


@pytest.mark.parametrize("key", ("N", "\r", " "))
def test_any_key_says_no_to_a_new_game_while_it_thinks_too(game, key):
    game.level(60)
    game.move("e4")
    thinks(game)
    game.machine.type(NEW)
    game.message(SURE)
    thinks(game)
    game.machine.type(key)
    if key == " ":
        game.computer_moves()
    for _ in range(9):
        game.machine.go_on()
    game.machine.type(NEW)                              # it asks again
    for _ in range(50):
        game.machine.go_on()
    game.message(SURE)
    game.agree()
    game.new_is_sure()


def test_resigning(game):
    game.level(1)
    game.move("e4")
    game.computer_moves()
    game.resign(chess.WHITE)
    game.prompt("F6: NEW GAME. F2: TAKE BACK")
    game.not_resigned()
    game.resign(chess.WHITE)
    game.new()
    game.level(120)
    game.move("e4")
    thinks(game)
    game.resign(chess.WHITE)                            # the human, though the computer is to move
    game.not_resigned()
    thinks(game)
    game.new()
    game.two_people()
    game.moves(PROMOTES + " axb8=N")
    game.resign(chess.BLACK)
    game.not_resigned()
    game.move("hxg1=R")
    game.back()
    game.back()


def test_resigning_before_the_first_move(game):
    game.two_people()
    game.resign(chess.WHITE)
    game.prompt("F6: NEW GAME")
    game.machine.type(BACK)
    game.message("CANNOT TAKE BACK")
    game.agree()
    game.new()


def thinks(game):
    """It is under way: it says how deep it has looked."""
    game.prompt("THE COMPUTER THINKS. SPACE: MOVE NOW")
    game.wait(lambda: re.fullmatch(r"DEPTH [2-9]", game.panel(BEST + 2)), "depth 2")
    assert re.fullmatch(r"[+-]\d+\.\d\d", game.panel(BEST + 1)), game.panel(BEST + 1)
    move = chess.Move.from_uci(game.panel(BEST).lower())
    assert move in game.board.legal_moves


@pytest.mark.parametrize("seconds", LEVELS)
def test_the_time_of_a_level(game, seconds):
    game.level(seconds)
    game.move("e4")
    began = game.jiffies()
    game.computer_moves(seconds + 5)
    assert 60 * seconds <= game.jiffies() - began <= 60 * seconds + 30


def test_move_now(game):
    game.level(120)
    game.move("e4")
    thinks(game)
    game.picture("thinking")
    game.machine.type("X" + HINT + " ")                 # the first two are for nothing now
    began = game.jiffies()
    game.computer_moves()
    assert game.jiffies() - began <= 60


@pytest.mark.parametrize("human", [chess.WHITE, chess.BLACK])
def test_a_move_typed_too_early_is_for_nothing(game, human):
    """Nor does it cost time. All digits are in it, and the search goes on."""
    game.level(60)
    if human:
        game.move("e4")
    else:
        game.change(chess.BLACK)
        game.players[chess.WHITE] = "COMPUTER"
        game.machine.type(WHITE)
    began = game.jiffies()
    for move in "G1F3", "E7E5", "B8C6", "D2D4", "A7A8Q", "A9":
        thinks(game)
        game.machine.type(move + "\r")
        for _ in range(3):
            game.machine.go_on()
        assert not game.look()[MESSAGE].strip()
        game.agree()
    game.computer_moves(70)
    assert 3600 <= game.jiffies() - began <= 3630
    game.prompt(READY)


def test_a_new_game_and_take_back_while_it_thinks(game):
    game.level(120)
    game.move("e4")
    thinks(game)
    game.new()
    game.prompt(READY)
    game.move("d4")
    thinks(game)
    game.back()
    game.prompt(READY)
    game.level(1)
    game.move("c4")
    game.computer_moves()
    game.back(2)                                        # its move and that of the player
    game.change(chess.WHITE)
    game.computer_moves()
    game.change(chess.BLACK)
    game.machine.type(BACK)                             # the first move is its own: it comes back, and it begins again
    game.machine.until_drawn()
    game.taken_back = game.board.pop()
    game.agree()
    game.computer_moves()
    assert not game.look()[MESSAGE].strip()             # nothing was refused
    game.change(chess.WHITE)
    game.change(chess.BLACK)
    game.new()
    game.move("e4")
    game.computer_moves()


def test_no_key_is_lost_while_moves_are_taken_back(game):
    """Taking back sends ticks, as a search does, but the keys are for the loop."""
    game.two_people()
    game.moves("Nf3 Nf6 Ng1 Ng8 e4 e5 d4 d5")
    game.machine.type(BACK * 4 + "D2D3\r")
    for _ in range(4):
        game.board.pop()
    game.board.push_uci("d2d3")
    game.wait(lambda: game.panel(LAST) == "3.D2D3", "the move")
    game.prompt(READY)                                  # all is drawn
    game.agree()


def hint(game):
    """The move that the game says when it has thought about one."""
    game.wait(lambda: re.fullmatch("HINT: ([A-H][1-8]){2}", game.look()[MESSAGE].strip()), "a hint")
    move = chess.Move.from_uci(game.look()[MESSAGE][6:].strip().lower())
    assert move in game.board.legal_moves
    game.prompt(READY)
    game.agree()
    return move


def test_a_hint(game):
    game.level(1)
    game.two_people()
    game.machine.type(HINT)
    game.move(hint(game))
    game.wait(lambda: not game.best(), "a clear panel")  # that was for the position before
    game.new()
    game.moves("e4 e5 Bc4 Nc6 Qh5 Nf6")
    game.machine.type(HINT)
    assert game.board.san(hint(game)) == "Qxf7#" and game.panel(BEST + 1) == "MATE IN 1"
    game.change(chess.BLACK)
    game.new()
    for _ in range(8):
        game.machine.type(HINT)
        move = hint(game)
        game.picture("middle")
        game.move(move)
        game.computer_moves()
    game.level(120)
    game.machine.type(HINT)
    game.prompt("LOOKING FOR A HINT. SPACE: AT ONCE")
    game.new()
    game.machine.type(HINT)
    game.prompt("LOOKING FOR A HINT. SPACE: AT ONCE")
    game.machine.type(" ")
    began = game.jiffies()
    hint(game)
    assert game.jiffies() - began <= 120                # with the time between two looks at the screen


def test_the_players_change_in_the_middle(game):
    game.level(1)
    game.change(chess.WHITE)                            # both are the computer now
    for _ in range(4):
        game.computer_moves()
    game.change(chess.BLACK)
    while game.board.turn:
        game.computer_moves()
    for _ in range(2):
        game.move(next(iter(game.board.legal_moves)))
        game.computer_moves()
    game.back(2)
    game.change(chess.WHITE)
    game.move(next(iter(game.board.legal_moves)))
    game.move(next(iter(game.board.legal_moves)))


def test_the_computer_against_a_bad_player(game):
    chance = random.Random(3)
    game.level(1)
    while not game.over():
        game.move(chance.choice(list(game.board.legal_moves)))
        if not game.over():
            game.computer_moves()
    assert game.state() == "BLACK WINS: CHECKMATE"


def test_the_computer_against_itself(game):
    game.level(1)
    game.change(chess.WHITE)
    while not game.over():
        game.computer_moves()
    game.new()                                          # and it begins another one
    game.computer_moves()
    if isinstance(game.machine, Sim):                   # VICE shows no moment as short as this
        assert game.best()
        game.wait(lambda: not game.best(), "a clear panel for the other side")


def test_the_panel_says_what_the_engine_does(game):
    game.level(1)
    signs = set()
    for move in "a3", "h3", "Nc3":
        game.move(move)
        game.computer_moves()
        score = int.from_bytes(game.machine.read(BLOCK + 21, 2), "little", signed=True)
        assert abs(score) < 10000
        signs.add(score < 0)
        assert game.best() == ["BEST MOVE", game.board.peek().uci().upper(), f"{score / 100:+.2f}",
                               f"DEPTH {game.machine.read(BLOCK + 27, 1)[0]}"]
        if len(signs) == 1:
            game.machine.type(HINT)                     # seen from the other side the sign is the other one
            hint(game)
            score = int.from_bytes(game.machine.read(BLOCK + 21, 2), "little", signed=True)
            assert game.best()[2] == f"{score / 100:+.2f}"
            signs.add(score < 0)
    assert signs == {True, False}


@pytest.mark.parametrize("program", ["chess-alone.prg", "example.prg"])
@pytest.mark.parametrize("place, fits", [
    (("TT=0xC000",), False), (("WORK=0xC000", "TT=0x8000"), False), (("TT=0xC000", "TT_KB=2"), False),
    (("TT=0xC000", "TT_KB=0"), True), (("WORK=0x9000", "TT=0x8000"), True)])
def test_a_program_in_c_whose_stack_the_engine_would_use_is_not_built(library, tmp_path, program, place, fits):
    made = make(f"{tmp_path}/{program}", f"IMAGE={tmp_path}", *place)
    assert (made.returncode == 0) == fits, made.stderr
    assert ("has its stack there" in made.stderr) != fits


@pytest.fixture(scope="module")
def library(tmp_path_factory):
    made = make("game")
    if "is part of the llvm-mos SDK" in made.stderr:
        pytest.skip(made.stderr.strip())
    assert made.returncode == 0, made.stdout + made.stderr
    built = tmp_path_factory.mktemp("chess") / "c64.so"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", ROOT / "tests/c64.c",
                    ROOT / "tools/sim/nmos6502.c", ROOT / "tools/sim/cpu6502.c", "-o", built], check=True)
    return ctypes.CDLL(str(built))


@pytest.fixture
def game(library):
    return Game(Sim(library))
