"""Self-play data: what `model gen` writes and what dataset.py reads back."""
import resource
import signal
import subprocess
import sys
from pathlib import Path

import chess
import numpy as np
import pytest

from test_perft import model  # noqa: F401

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/train"))
import dataset  # noqa: E402

NODES = 25      # per move of the games in played


def gen(model, *args, **options):  # noqa: F811
    return subprocess.run([model, "gen", *map(str, args)], capture_output=True, text=True,
                          timeout=60, **options)


def make(model, folder, name, seed, games, nodes):  # noqa: F811
    """Runs gen; returns the data file and, per game, (result, reason, moves)."""
    out, moves = folder / f"{name}.bin", folder / f"{name}.txt"
    result = gen(model, seed, games, nodes, out, moves)
    assert result.returncode == 0 and not result.stderr, result.stderr
    lines = [line.split() for line in moves.read_text().splitlines()]
    return out, [(line[0], line[1], line[2:]) for line in lines]


def games_of(data):
    """The records of each game, without the separators."""
    ends = np.flatnonzero(dataset.is_separator(data))
    return [data[start + 1:end] for start, end in zip([-1, *ends[:-1]], ends)]


def placement(record):
    squares = dataset.unpack(record["board"][None])[0]
    board = chess.Board(None)
    for square, code in enumerate(squares):
        if code:
            board.set_piece_at(square, chess.Piece(int(code) & 7, not code >> 3))
    return board.board_fen()


def end_of(board):
    """The rule that ends the game in this position, or None."""
    if board.is_checkmate():
        return "checkmate"
    if board.is_stalemate():
        return "stalemate"
    if board.is_insufficient_material():
        return "insufficient"
    if board.halfmove_clock >= 100:
        return "fifty"
    if board.is_repetition(3):
        return "threefold"
    if len(board.move_stack) >= 300:
        return "length"
    return None


@pytest.fixture(scope="module")
def played(model, tmp_path_factory):  # noqa: F811
    # So few nodes that every ending below comes up often: the rarest 18 times or more.
    out, games = make(model, tmp_path_factory.mktemp("gen"), "played", 8, 1000, NODES)
    return dataset.load([out]), games


def test_games_end_by_the_rules(played):
    data, games = played
    results = {"1-0": 2, "1/2-1/2": 1, "0-1": 0}
    assert len(games) == 1000
    for (result, reason, moves), records in zip(games, games_of(data), strict=True):
        board = chess.Board()
        for i, uci in enumerate(moves):
            assert i < 8 or end_of(board) is None, (i, moves)
            board.push_uci(uci)                 # raises if illegal
        assert end_of(board) == reason, moves
        winner = "0-1" if board.turn == chess.WHITE else "1-0"
        assert result == (winner if reason == "checkmate" else "1/2-1/2")
        assert all(records["result"] == results[result])
    assert {reason for _, reason, _ in games} >= {"checkmate", "insufficient", "fifty", "threefold", "length"}
    assert len({tuple(moves[:8]) for _, _, moves in games}) == 1000


def test_exactly_the_quiet_searched_positions_are_recorded(model, played):  # noqa: F811
    """Also the round trip: board, side and score of each record. The line
    protocol repeats the searches of gen, telling what each of them found."""
    data, games = played
    games, recorded = games[:15], games_of(data)[:15]
    lines = []
    for _, _, moves in games:
        lines.append("new")
        for i in range(8, len(moves)):
            lines += [f"position startpos moves {' '.join(moves[:i])}", f"go nodes {NODES}"]
    output = subprocess.run([model], input="\n".join(lines), capture_output=True, text=True,
                            timeout=60, check=True).stdout
    found = iter(line.split() for line in output.splitlines())

    skipped = {"check": 0, "capture or promotion": 0, "no iteration": 0}
    for (_, _, moves), records in zip(games, recorded, strict=True):
        board = chess.Board()
        expected = []
        for i, uci in enumerate(moves):
            move = chess.Move.from_uci(uci)
            if i >= 8:
                _, best, _, score, _, _, _, depth = next(found)
                assert best == uci
                if board.is_check():
                    skipped["check"] += 1
                elif board.is_capture(move) or move.promotion:
                    skipped["capture or promotion"] += 1
                elif depth == "0":
                    skipped["no iteration"] += 1
                else:
                    white = int(score) if board.turn == chess.WHITE else -int(score)
                    expected.append((board.board_fen(), int(board.turn == chess.BLACK), white))
            board.push(move)
        assert [(placement(r), int(r["side"]), int(r["score"])) for r in records] == expected
    assert all(skipped.values()), skipped


def test_a_search_without_a_finished_iteration_records_nothing(model, tmp_path):  # noqa: F811
    out, games = make(model, tmp_path, "shallow", 1, 3, 1)
    assert out.read_bytes() == b"\xff" * 36 * 3 and len(games) == 3


def test_each_game_depends_only_on_seed_and_index(model, tmp_path):  # noqa: F811
    five, five_games = make(model, tmp_path, "five", 7, 5, 200)
    again, _ = make(model, tmp_path, "again", 7, 5, 200)
    two, two_games = make(model, tmp_path, "two", 7, 2, 200)
    other, other_games = make(model, tmp_path, "other", 8, 5, 200)
    assert five.read_bytes() == again.read_bytes()
    assert five.read_bytes().startswith(two.read_bytes()) and two_games == five_games[:2]
    openings = [tuple(moves[:8]) for _, _, moves in five_games + other_games]
    assert len(set(openings)) == 10


def test_the_moves_file_is_optional(model, tmp_path):  # noqa: F811
    with_moves, _ = make(model, tmp_path, "a", 3, 2, 100)
    result = gen(model, 3, 2, 100, tmp_path / "b.bin")
    assert result.returncode == 0 and not result.stderr
    assert (tmp_path / "b.bin").read_bytes() == with_moves.read_bytes()
    assert sorted(p.name for p in tmp_path.iterdir()) == ["a.bin", "a.txt", "b.bin"]


@pytest.mark.parametrize("args", [
    (), (1, 1, 100), ("x", 1, 100, "out"), (-1, 1, 100, "out"), (1, 0, 100, "out"),
    (1, "2x", 100, "out"), (1, 1, 0, "out"), (1, 1, 4294967296, "out"), (1, 1, 100, ""),
    (1, 1, 100, "no/such/folder/out"), (1, 1, 100, "out", "no/such/folder/moves"),
    (1, 1, 100, "out", "out"), (1, 1, 100, "out", "moves", "more"),
])
def test_bad_arguments(model, tmp_path, args):  # noqa: F811
    result = gen(model, *args, cwd=tmp_path)
    assert result.returncode != 0 and result.stderr
    assert not (tmp_path / "out").exists() and not list(tmp_path.glob("out.*"))


@pytest.mark.parametrize("existing", ["out", "moves"])
def test_existing_files_are_left_alone(model, tmp_path, existing):  # noqa: F811
    (tmp_path / existing).write_text("keep")
    result = gen(model, 1, 1, 100, "out", "moves", cwd=tmp_path)
    assert result.returncode != 0 and result.stderr
    assert (tmp_path / existing).read_text() == "keep"
    assert [p.name for p in tmp_path.iterdir()] == [existing]


def limit_file_size():
    signal.signal(signal.SIGXFSZ, signal.SIG_IGN)   # so that write fails instead
    resource.setrlimit(resource.RLIMIT_FSIZE, (100, 100))


@pytest.mark.parametrize("games", [1, 40])      # fails at close; fails while writing
def test_a_failed_write_leaves_no_file(model, tmp_path, games):  # noqa: F811
    result = gen(model, 1, games, 100, tmp_path / "out", preexec_fn=limit_file_size)
    assert result.returncode == 1 and "cannot write" in result.stderr
    assert not list(tmp_path.iterdir())


# ---- dataset.py ----

def fake(games, first=0):
    """A file's records: `games` games of 0 to 3 records, each scored with its number."""
    records = []
    for game in range(first, first + games):
        rows = np.zeros(game % 4 + 1, dataset.RECORD)
        rows["score"] = game
        rows.view(np.uint8)[-36:] = 0xFF
        records.append(rows)
    return np.concatenate(records)


def test_split_is_by_game_across_files(tmp_path):
    for name, first in (("a", 0), ("b", 5000)):
        fake(5000, first).tofile(tmp_path / name)
    data = dataset.load([tmp_path / "a", tmp_path / "b"])
    train, validation = dataset.split(data, 1)
    assert not dataset.is_separator(train).any() and not dataset.is_separator(validation).any()
    assert len(train) + len(validation) == (~dataset.is_separator(data)).sum()
    assert not set(train["score"]) & set(validation["score"])
    assert 0.08 < len(set(validation["score"])) / 7500 < 0.12    # a quarter have no records
    assert np.array_equal(dataset.split(data, 1)[1], validation)
    assert not np.array_equal(dataset.split(data, 2)[1], validation)


@pytest.mark.parametrize("content", [b"", b"\xff" * 35, b"\xff" * 37, b"\0" * 36,
                                     b"\xff" * 36 + b"\0" * 36])
def test_load_rejects_a_damaged_file(tmp_path, content):
    (tmp_path / "bad.bin").write_bytes(content)
    with pytest.raises(ValueError, match="bad.bin"):
        dataset.load([tmp_path / "bad.bin"])


def test_positions_with_a_bare_king_are_left_out():
    def record(**squares):
        codes = np.zeros(64, np.uint8)
        for square, code in squares.items():
            codes[chess.parse_square(square)] = code
        return codes[::2] | codes[1::2] << 4

    records = np.zeros(4, dataset.RECORD)
    records["board"] = [record(e1=6, e8=14, d1=5), record(e1=6, e8=14, d8=13),
                        record(e1=6, e8=14, a2=1, h7=9), record(e1=6, e8=14, a2=1, a8=12)]
    records["score"] = [1, 2, 3, 4]
    assert dataset.contested(records)["score"].tolist() == [3, 4]


def test_unpack():
    boards = np.zeros((1, 32), np.uint8)
    boards[0, 0], boards[0, 31] = 0x24, 0xE9        # a1 b1 ... g8 h8
    squares = dataset.unpack(boards)
    assert squares.shape == (1, 64) and list(squares[0, [0, 1, 62, 63]]) == [4, 2, 9, 14]
