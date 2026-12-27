"""Colossus's files are not in the repository. Without any of them the tests that play it are skipped, and say why; with
only some of them, or without its simulator, which make builds, they fail."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/match"))
from colossus import REPO, ColossusMissing  # noqa: E402


@pytest.hookimpl(wrapper=True)
def pytest_runtest_call():
    try:
        return (yield)
    except ColossusMissing as missing:
        if (REPO / "build/colossus_extract").exists():
            raise
        pytest.skip(str(missing))
