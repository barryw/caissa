"""make, and make clean, which must leave what the build did not make: build/ and core/build/ also hold matches, training
data and Colossus's files, and none of those can be made again."""
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def test_clean_removes_what_the_build_made_and_nothing_else(tmp_path):
    tree = tmp_path / "tree"
    shutil.copytree(ROOT / "core", tree / "core", ignore=shutil.ignore_patterns("build", "__pycache__", ".pytest_cache"))
    for folder in ("fast6502_bridge", "fastcolossus"):
        shutil.copytree(ROOT / "tools" / folder, tree / "tools" / folder, ignore=shutil.ignore_patterns("fastcolossus"))
    shutil.copy2(ROOT / "Makefile", tree)

    def files():
        return {str(p.relative_to(tree)) for p in tree.rglob("*") if p.is_file()}

    def make(*arguments):
        made = subprocess.run(["make", "-C", *map(str, arguments)], capture_output=True, text=True)
        assert made.returncode == 0, made.stdout + made.stderr

    source = files()
    make(tree)
    assert "core/build/6502/core.bin" in files()
    make(tree / "core", "-j4", "build", "build/keycolossus", "build/chesscard", "build/6502/shadow", "build/6502/core_sim",
         "build/6502/core.prg")
    make(tree / "core", "EVAL=hand", "build/hand/test_eval", "build/hand/kernel.size", "build/hand/run_timing")
    (tree / "core/build/curve/san_test_eval").touch()     # to link it takes sanitizers that not every clang has
    others = {"build/colossus_extract/runtime/ready.ram.bin", "core/build/match/games.pgn", "core/build/6502/notes.txt",
              "core/build/curve/NET.h",
              "core/build/curve/test_games.pgn", "core/build/curve/test_match/games.pgn",
              "core/build/curve/test_positions.txt", "core/build/hand/san_test_log.txt"}
    for name in others:
        (tree / name).parent.mkdir(parents=True, exist_ok=True)
        (tree / name).write_text("not made by make")
    make(tree, "clean")
    assert files() == source | others
