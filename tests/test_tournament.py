"""The tournament program of examples/tournament as its player meets it, in the simulator: keys are typed, the screen is read,
and python-chess says whether what is on it can be: every move, and every main line."""
import ctypes
import os
import random
import re
import subprocess

import chess
import pytest

from test_chess import DELETE, Sim
from test_shadow import ROOT, make

EVAL = os.environ.get("EVAL", "curve")
MADE = ROOT / ("build/tournament" if EVAL == "curve" else f"build/{EVAL}/tournament")
BLOCK, LOG = 0x4440, 0xCC00 if EVAL == "curve" else 0xBC00
SCREEN, LIST = 0xE000, 0xE400
F1, F3, F5, F7 = map(chr, range(0x85, 0x89))
STATUS, NOW, LINES, SAYS, MESSAGE, PROMPT = 6, 11, 13, 21, 22, 23
PANEL = 20
YOURS, ITS = "Your move, like e2e4:", "Caissa thinks. SPACE: move now"
SHAPES = dict(zip(range(0x5A, 0x60), "PNBRQK"))


class Machine(Sim):
    def __init__(self, library):
        self.library = library
        library.memory.restype = ctypes.POINTER(ctypes.c_uint8 * 65536)
        self.memory = library.memory().contents
        program = (MADE / "caissa.prg").read_bytes()
        ctypes.memset(self.memory, 0xAA, 65536)
        ctypes.memset(self.memory, 0, 0x100)
        ctypes.memmove(ctypes.byref(self.memory, 0x0801), program[2:], len(program) - 2)
        library.start(int(re.search(rb"\x9e *(\d+)", program[:20])[1]))

    def clock(self, jiffies):
        """The KERNAL's clock, set to another time."""
        for i, byte in enumerate(jiffies.to_bytes(3, "big")):
            self.memory[0xA0 + i] = byte


class Game:
    def __init__(self, machine, keys="", side=chess.WHITE):
        """keys: for the settings. side: the player's."""
        self.machine, self.board, self.side, self.lines = machine, chess.Board(), side, []
        self.expected = self.surprised = 0
        self.wait(lambda: "RETURN" in self.look()[15], "the settings")
        machine.type(keys + "\r")
        self.wait(lambda: self.look()[PROMPT] in (YOURS, ITS), "the game")

    def look(self, base=SCREEN):
        def sign(code):
            code &= 0x7F
            return SHAPES.get(code) or (chr(code + 96) if 0 < code < 27 else chr(code) if 32 <= code < 91 else "#")
        screen = self.machine.read(base, 1000)
        return ["".join(map(sign, screen[n:n + 40])).rstrip() for n in range(0, 1000, 40)]

    def wait(self, true, what, seconds=60):
        for _ in range(50 * seconds):
            if true():
                return
            self.machine.go_on()
        raise AssertionError(f"{what} does not come:\n" + "\n".join(self.look()))

    def word(self, address):
        return int.from_bytes(self.machine.read(address, 2), "little")

    def number(self):
        return self.word(BLOCK + 50)

    def squares(self):
        screen = [line.ljust(40) for line in self.look()]
        return {chess.square(file, rank): screen[8 - rank][2 + 2 * file] for file in range(8) for rank in range(8)}

    def agree(self):
        """The board is what python-chess has, as soon as it is drawn."""
        pieces = {square: piece.symbol().upper() for square, piece in self.board.piece_map().items()}
        self.wait(lambda: {square: sign for square, sign in self.squares().items() if sign not in ".:"} == pieces,
                  f"this position\n{self.board}\n", 2)

    def main_lines(self):
        """The rows of the search that has just ended, from the position before its move."""
        found = []
        for text in self.look()[LINES:LINES + 5]:
            if match := re.fullmatch(r"([ \d]\d) (.{6}) ([ \d]{3}:\d\d)[ *](.*)", text):
                board = self.board.copy()
                for move in match[4].split():
                    board.push(self.legal(board, move))
                found.append(match[4].split())
        return found

    @staticmethod
    def legal(board, text):
        """A move as the program writes it: it does not say which of two pieces it is."""
        plain = {re.sub(r"[+#=]", "", re.sub(r"^([NBRQK])[a-h1-8]*(x?[a-h][1-8])", r"\1\2", board.san(m))): m for m in board.legal_moves}
        assert text in plain, f"{text} is not legal:\n{board}"
        return plain[text]

    def type_move(self, move):
        self.machine.type(move.uci()[:4].upper() + (move.uci()[4:].upper()) + "\r")

    def answer(self, seconds=60):
        """Its move, after which it is the player's turn."""
        count = len(self.board.move_stack)
        self.wait(lambda: self.number() > count and self.word(BLOCK + 32) > count
                  and (self.look()[PROMPT] == YOURS or " wins" in self.look()[STATUS] or "Draw" in self.look()[STATUS]), "its move", seconds)
        code = self.word(LOG + 2 * count)
        promotes = {0x00: chess.QUEEN, 0x08: chess.ROOK, 0x80: chess.BISHOP, 0x88: chess.KNIGHT}[code >> 8 & 0x88]
        start, end = (chess.square(place & 7, place >> 4) for place in (code & 0x77, code >> 8 & 0x77))
        pawn = self.board.piece_type_at(start) == chess.PAWN and chess.square_rank(end) in (0, 7)
        move = chess.Move(start, end, promotes if pawn else None)
        assert move in self.board.legal_moves
        assert f"{chess.square_name(start)}-{chess.square_name(end)}" in self.look()[SAYS]
        self.board.push(move)
        self.agree()
        over = " wins" in self.look()[STATUS] or "Draw" in self.look()[STATUS]
        assert over == is_over(self.board), self.look()[STATUS]
        assert not self.machine.memory[0xD404] and not self.machine.memory[0xD418], "the beep goes on"
        return move

    def expects(self):
        status = self.look()[STATUS][PANEL:]
        said = re.fullmatch(r"I expect (\S+)", status.strip())      # without the move it is being drawn
        return self.legal(self.board, said[1]) if said else None

    def jiffies(self):
        return int.from_bytes(self.machine.read(0xA0, 3), "big")


def is_over(board):
    """As the engine has it: a draw by repetition or 50 moves is one when it is there, not when a move could bring it."""
    return board.is_game_over() or board.is_repetition(3) or board.halfmove_clock >= 100


def test_a_repetition_that_is_only_possible_ends_no_game():
    board = chess.Board()
    for uci in "g1f3 g8f6 f3g1 f6g8 g1f3 g8f6 f3g1".split():
        board.push_uci(uci)
    assert board.is_game_over(claim_draw=True) and not is_over(board)
    board.push_uci("f6g8")
    assert is_over(board)


@pytest.fixture(scope="module")
def library(tmp_path_factory):
    made = make("tournament", "TOURNAMENT_FILE=caissa.prg")
    if "is part of the llvm-mos SDK" in made.stderr:
        pytest.skip(made.stderr.strip())
    assert made.returncode == 0, made.stdout + made.stderr
    built = tmp_path_factory.mktemp("tournament") / "c64.so"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", ROOT / "tests/c64.c",
                    ROOT / "tools/sim/nmos6502.c", ROOT / "tools/sim/cpu6502.c", "-o", built], check=True)
    return ctypes.CDLL(str(built))


@pytest.fixture
def machine(library):
    return Machine(library)


def test_a_game_with_its_lines_and_its_guesses(machine):
    """The player plays the expected move and another in turn. The lines are the engine's after the move, and legal; most have
    an answer in them, which only the right hash can find."""
    game = Game(machine, "TTTT")                        # 10 seconds a move
    lines = expected = surprised = 0
    long = 0
    for turn in range(24):
        for _ in range(150):                            # three seconds of its thinking
            machine.go_on()
        guess = game.expects()
        if guess and turn % 2:
            move = guess
        else:
            move = min(game.board.legal_moves, key=lambda m: (m == guess, m.uci()))
        game.type_move(move)
        said = "EXPECTED!" if move == guess else "SURPRISE!" if guess else "Thinks"
        game.wait(lambda: said in game.look()[STATUS] or "I expect" in game.look()[STATUS] or "book" in game.look()[SAYS], said)
        expected += said == "EXPECTED!"
        surprised += said == "SURPRISE!"
        game.board.push(move)
        game.wait(lambda: game.look()[PROMPT] == ITS or game.number() > len(game.board.move_stack), "its turn")
        game.agree()
        if game.look()[PROMPT] == ITS:
            for _ in range(100):
                machine.go_on()
            if game.look()[PROMPT] == ITS:              # it is not in the middle of drawing: this stands still
                machine.library.run(SCREEN + 40 * 9 + 39, ctypes.c_uint64(5_000_000))
                found = game.main_lines()
                lines += len(found)
                long += sum(len(line) > 1 for line in found)
        game.answer()
        if is_over(game.board):
            break
    assert expected >= 3 and surprised >= 3, (expected, surprised)
    assert lines > 20 and long > lines / 2, (lines, long)


def test_there_is_room_on_both_stacks(machine):
    """The hook, in C, is on top of the engine's search; the C64 has an interrupt and the caller of SYS there, too."""
    game = Game(machine, "TTTB")                        # 30 seconds a move
    for move in "a2a3", "b2b4":
        game.type_move(chess.Move.from_uci(move))
        game.board.push_uci(move)
        game.answer(70)                                 # it may take twice its time
    for address, size in (0x0400, 1024), (0x0100, 256):
        free = next((i for i, byte in enumerate(machine.read(address, size)) if byte != 0xAA), size)
        assert free >= 48, f"{free} bytes are free at {address:04x}"


def test_white_for_the_engine_without_brain_and_book(machine):
    game = Game(machine, "CTTTTPB", chess.BLACK)
    began = game.jiffies()
    game.answer()
    assert "book" not in game.look()[SAYS] and 200 <= game.jiffies() - began <= 1300
    for _ in range(150):
        machine.go_on()
    assert game.look()[STATUS][PANEL:] == "Your turn" and not game.look()[NOW]
    game.type_move(chess.Move.from_uci("e7e5"))
    game.board.push_uci("e7e5")
    game.answer()


def test_what_is_refused(machine):
    game = Game(machine, "TTTTB")
    for typed, said in (("E2E9", "No such move. Type it like e2e4 or e7e8q"), ("E7E5", "No such move. Type it like e2e4 or e7e8q"),
                        ("E2E5", "That move is not legal"), ("E2E", "No such move. Type it like e2e4 or e7e8q")):
        machine.type(typed + "\r")
        game.wait(lambda: game.look()[MESSAGE] == said, said)
        game.agree()
        game.wait(lambda: game.look()[PROMPT] == YOURS, "the prompt")
    machine.type("E2E5" + DELETE + "4\r")
    game.board.push_uci("e2e4")
    game.answer()


@pytest.mark.parametrize("brain", ["", "P"])
def test_taking_back(machine, brain):
    game = Game(machine, "TTTT" + brain)
    for move in "e2e4", "g1f3":
        game.type_move(chess.Move.from_uci(move))
        game.board.push_uci(move)
        game.answer()
    machine.type(F1)
    game.wait(lambda: game.number() == 2, "the position before")
    game.board.pop(), game.board.pop()
    game.wait(lambda: game.look()[PROMPT] == YOURS, "the prompt")
    game.agree()
    game.type_move(chess.Move.from_uci("a2a3"))         # out of the book: it thinks
    game.board.push_uci("a2a3")
    game.wait(lambda: game.look()[PROMPT] == ITS, "its turn")
    machine.type(F1)
    game.wait(lambda: game.look()[PROMPT] == YOURS, "the prompt")
    game.board.pop()
    game.agree()
    assert game.number() == 2


def test_taking_back_the_move_that_was_expected(machine):
    game = Game(machine, "TB")                          # 3 minutes a move
    game.wait(game.expects, "a guess")
    guess = game.expects()
    game.type_move(guess)
    game.wait(lambda: "EXPECTED!" in game.look()[STATUS], "EXPECTED!")
    game.board.push(guess)
    game.agree()
    machine.type(F1)
    game.wait(lambda: game.look()[PROMPT] == YOURS, "the prompt")
    game.board.pop()
    game.agree()
    assert game.number() == 0
    game.wait(game.expects, "a guess")
    game.type_move(guess)
    game.wait(lambda: "EXPECTED!" in game.look()[STATUS], "EXPECTED!")
    game.board.push(guess)
    machine.type(" ")
    game.answer(5)


def test_the_time_is_over_and_the_game_goes_on(machine):
    game = Game(machine)
    hour = 3600 * 60
    game.wait(lambda: "You:" in game.look()[7], "what the engine thinks")
    machine.clock(game.jiffies() + 2 * hour + 60)
    game.wait(lambda: "White is over the time" in game.look()[MESSAGE], "the warning")
    assert "-0:00:" in game.look()[2]
    game.type_move(chess.Move.from_uci("a2a3"))
    game.board.push_uci("a2a3")
    game.wait(lambda: game.look()[PROMPT] == ITS, "its turn")
    machine.clock(game.jiffies() + 2 * hour)            # its own time, too: then it moves at once
    game.answer(5)
    assert "-" in game.look()[4]
    began = game.jiffies()
    game.type_move(chess.Move.from_uci("a3a4"))
    game.board.push_uci("a3a4")
    game.answer()
    assert game.jiffies() - began <= 31 * 60


def careful(board, chance):
    """A move that wins or keeps material, as far as one half-move of the other side shows, and allows no mate at once."""
    worth = {None: 0, chess.PAWN: 1, chess.KNIGHT: 3, chess.BISHOP: 3, chess.ROOK: 5, chess.QUEEN: 9, chess.KING: 0}

    def gain(position, move):
        return worth[position.piece_type_at(move.to_square)] + worth[move.promotion]

    def value(move):
        after = board.copy(stack=False)
        after.push(move)
        worst = 0
        for reply in after.legal_moves:
            taken = gain(after, reply)
            if after.is_attacked_by(not after.turn, reply.to_square):
                taken -= worth[after.piece_type_at(reply.from_square)]
            worst = max(worst, taken)
            after.push(reply)
            worst = 99 if after.is_checkmate() else worst
            after.pop()
        return gain(board, move) - worst, chance.random()
    return max(board.legal_moves, key=value)


def test_forty_moves_and_forty_more(machine):
    """After move 40 each side has two hours more and 40 moves to go."""
    def clock(row):
        time, count = re.fullmatch(r"(\d:\d\d:\d\d) +(\d+) to go", game.look()[row][PANEL:].strip()).groups()
        return time, int(count)

    game = Game(machine, "PB")
    chance = random.Random(2)
    for move in range(1, 42):
        chosen = careful(game.board, chance)
        game.type_move(chosen)
        game.board.push(chosen)
        game.wait(lambda: game.look()[PROMPT] == ITS, "its turn")
        machine.type(" ")
        game.answer()
        assert not is_over(game.board), "another seed is needed"
        for row in 2, 4:
            time, count = clock(row)
            assert count == 40 - move % 40
            assert time[0] in ("1" if move < 40 else "3")


def test_midnight_and_a_pause(machine):
    """The KERNAL's clock begins again after 24 hours, and a pause costs nobody time."""
    def used():
        hours, minutes, seconds = map(int, game.look()[2][PANEL:].split()[0].split(":"))
        return 3600 * hours + 60 * minutes + seconds

    game = Game(machine, "TTTTP")
    machine.clock(24 * 3600 * 60 - 1)
    for _ in range(60):
        machine.go_on()
    before = used()
    machine.clock(10)
    for _ in range(100):
        machine.go_on()
    assert before <= used() <= before + 5
    machine.type(F3)
    game.wait(lambda: game.look()[MESSAGE].startswith("Pause"), "the pause")
    before = used()
    machine.clock(3600 * 60)
    machine.type(F3)
    game.wait(lambda: not game.look()[MESSAGE], "the end of the pause")
    for _ in range(100):
        machine.go_on()
    assert before <= used() <= before + 5


def test_the_list_and_a_new_game(machine):
    game = Game(machine, "TTTT")
    for move in "e2e4", "g1f3":
        game.type_move(chess.Move.from_uci(move))
        game.board.push_uci(move)
        game.answer()
    machine.type(F5)
    game.wait(lambda: machine.memory[0xD018] == 0x9A, "the list")
    moves = [move.uci() for move in game.board.move_stack]
    assert [line.split() for line in game.look(LIST)[2:4]] == [["1", *moves[:2]], ["2", *moves[2:]]]
    machine.type(F5)
    game.wait(lambda: machine.memory[0xD018] == 0x8A, "the game")
    machine.type(F7)
    game.wait(lambda: game.look()[MESSAGE].startswith("Really"), "the question")
    machine.type(F7)
    game.wait(lambda: "RETURN" in game.look()[15], "the settings")
    game = Game(machine, "")
    game.agree()


def test_to_the_end(machine):
    """It mates a player who only moves his rook's pawns and his king."""
    game = Game(machine, "TTTTP")
    while True:
        moves = sorted(game.board.legal_moves, key=lambda m: (game.board.piece_type_at(m.from_square) not in (chess.PAWN, chess.KING), m.uci()))
        game.type_move(moves[0])
        game.board.push(moves[0])
        if is_over(game.board):
            break
        count = len(game.board.move_stack)
        game.wait(lambda: game.number() > count, "its move")
        game.wait(lambda: game.look()[PROMPT] in (YOURS, "The game is over"), "the prompt")
        if game.look()[PROMPT] == "The game is over":
            code = game.word(LOG + 2 * count)
            start, end = (chess.square(place & 7, place >> 4) for place in (code & 0x77, code >> 8 & 0x77))
            pawn = game.board.piece_type_at(start) == chess.PAWN and chess.square_rank(end) == 0
            game.board.push(chess.Move(start, end, chess.QUEEN if pawn else None))
            break
        game.answer()
    assert game.board.is_checkmate() and game.look()[MESSAGE] == "Checkmate"
    assert game.look()[STATUS][PANEL:] == "Black wins"
    machine.type(F1)
    game.wait(lambda: game.look()[PROMPT] == YOURS, "the prompt")
    game.board.pop(), game.board.pop()
    game.agree()
