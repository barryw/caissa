"""make, and make clean, which must leave what the build did not make: build/ also holds matches, training data and
Colossus's files, and none of those can be made again."""
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_clean_removes_what_the_build_made_and_nothing_else(tmp_path):
    tree = tmp_path / "a tree"
    for folder in ("src", "examples", "model", "tests", "tools"):
        shutil.copytree(ROOT / folder, tree / folder, ignore=shutil.ignore_patterns("__pycache__"))
    for name in ("Makefile", "VERSION", "LICENSE", "CHANGELOG.md"):
        shutil.copy2(ROOT / name, tree)

    def files():
        return {str(p.relative_to(tree)) for p in tree.rglob("*") if p.is_file()}

    def make(*arguments):
        made = subprocess.run(["make", "-C", tree, *arguments], capture_output=True, text=True)
        assert made.returncode == 0, made.stdout + made.stderr

    source = files()
    make("image")
    assert "build/6502/core.bin" in files()
    make("-j4", "all", "relocatable", "sim6502-suites", "build/6502/core.prg", *(f"build/curve/test_{name}" for name in ("eval", "moves")))
    make("-j4", "EVAL=classic", "image", "relocatable", "build/classic/6502/core_sim", "build/classic/6502/shadow", "kernels", "build/classic/model",
         "build/classic/test_eval")
    assert {"build/classic/kernel-64.bin", "build/classic/model"} <= files()
    if subprocess.run(["make", "-C", tree, "game"], capture_output=True).returncode == 0:   # it takes the SDK of llvm-mos
        assert "build/6502/chess.prg" in files()
    (tree / "build/chess").mkdir()
    for model in ("pal", "ntsc"):                   # and these VICE
        for name in re.findall(r'picture\("(\w+)"\)', (tree / "tests/test_chess.py").read_text()):
            (tree / f"build/chess/{name}-{model}.png").touch()
    assert {name for name in files() - source if not name.startswith("build/")} == set()
    (tree / "build/curve/san_test_eval").touch()     # to link it takes sanitizers that not every clang has
    (tree / "build/coverage/tree").mkdir(parents=True)
    (tree / "build/coverage/summary.txt").touch()   # to make it takes all tests
    (tree / "build/curve.dylib").touch()             # the tests of training build it
    others = {"build/colossus_extract/runtime/ready.ram.bin", "build/match/games.pgn", "build/6502/notes.txt",
              "build/test_perft", "build/chess/notes.png", "build/match_games.pgn", "build/curve/NET.h",
              "build/curve/test_games.pgn", "build/curve/test_match/games.pgn",
              "build/curve/test_positions.txt", "build/curve/san_test_log.txt",
              "other/build/6502/core.bin", "build/strength/data/seed2101.bin"}
    for name in others:
        (tree / name).parent.mkdir(parents=True, exist_ok=True)
        (tree / name).write_text("not made by make")
    make("clean")
    assert files() == source | others
