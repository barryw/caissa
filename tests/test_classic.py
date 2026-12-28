"""Caïssa Classic, the evaluation without a network: that the build keeps the two evaluations apart."""
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]


def make(*arguments):
    return subprocess.run(["make", "-s", "-C", str(ROOT), *arguments], capture_output=True, text=True)


@pytest.fixture(scope="module")
def classic():
    made = make("EVAL=classic", "build/classic/model")
    assert made.returncode == 0, made.stderr
    return ROOT / "build/classic/model"


def answer(model):
    text = "position fen 4k3/pppppppp/8/8/8/8/PPPPPPPP/4KN2 w - - 0 1\ngo nodes 1\nquit\n"
    return subprocess.run([model], input=text, capture_output=True, text=True, check=True).stdout



@pytest.mark.parametrize("name", ["", "seed", "curve classic", "Classic"])
def test_another_evaluation_is_an_error(name):
    made = make(f"EVAL={name}", "help")
    assert made.returncode and "EVAL is curve or classic" in made.stderr


@pytest.mark.parametrize("target", ["image", "all", "build/6502/shadow", "build/6502/core_sim", "hosts", "release", "build/6502/core.prg"])
def test_what_needs_the_image_says_that_there_is_none(target):
    made = make("EVAL=classic", target)
    assert made.returncode and "there is no 6502 image of EVAL=classic yet" in made.stderr


def test_one_evaluation_is_never_taken_for_the_other(classic):
    """curve, classic, curve, without cleaning: the first and the third are the same files."""
    assert make("image", "build/curve/model").returncode == 0
    files = [ROOT / "build/6502/core.bin", ROOT / "build/6502/tables.s", ROOT / "build/curve/model"]
    before = [path.read_bytes() for path in files]
    assert make("EVAL=classic", "build/classic/model").returncode == 0
    assert make("image", "build/curve/model").returncode == 0
    assert [path.read_bytes() for path in files] == before
    assert answer(classic) != answer(ROOT / "build/curve/model")
