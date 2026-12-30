"""The documents for a developer: every block of code in them is cut from a program that is run here or in another test, every
command is one that works in the archive of a release, and every link leads somewhere.

A block is marked in the line before it: <!-- FILE --> if its lines stand in FILE as they are, <!-- archive TOOL... --> for
commands to be given in the unpacked archive, <!-- repository --> for commands in the repository, <!-- setup --> for those
that fetch the sources and what they need, which no test gives."""
import ctypes
import json
import os
import re
import shutil
import subprocess

import chess
import pytest

from test_release import CONTENT, VERSION, released    # noqa: F401, a fixture
from test_shadow import BUILD, ROOT, make

DOCUMENTS = [ROOT / "docs" / f"{name}.md" for name in ("GETTING-STARTED", "INTEGRATION", "API", "TROUBLESHOOTING")] + [ROOT / "README.md"]
# What runs each program that a block may come from. tests/vice_check.py needs VICE and the ROMs: only `make test-vice` starts it.
PROGRAMS = {
    "examples/first.a": "here", "examples/first.asm": "here", "examples/first.s": "here", "examples/first.c": "here",
    "examples/game.a": "here", "examples/placed.a": "here", "examples/chess/chess.c": "tests/test_chess.py",
    "examples/example.c": "tests/vice_check.py", "examples/example.bas": "tests/vice_check.py",
    "tools/sim/core_sim.c": "tests/test_core.py"}
KICKASS = os.environ.get("KICKASS", "")
CC64 = shutil.which("mos-c64-clang") or os.path.join(
    os.environ.get("MOS", os.path.expanduser("~/Git/llvm-mos/build/bin")), "mos-c64-clang")
WHITE, BLACK, NONE = 0, 2, 0xFF         # clocks of game.a
F1, F3, F5, F7, F2, F4, F6, F8 = map(chr, range(0x85, 0x8D))
RESULT_WHITE, RESULT_BLACK = 1, 2


# ---- the documents ----

def blocks(document):
    """(line, mark, text) of each block of code."""
    found, lines = [], document.read_text().split("\n")
    n = 0
    while n < len(lines):
        if lines[n].startswith("```"):
            end = lines.index("```", n + 1)
            mark = re.fullmatch(r"<!-- (.+) -->", lines[n - 1])
            found.append((n + 1, mark and mark[1], "\n".join(lines[n + 1:end]) + "\n"))
            n = end
        n += 1
    return found


def wrong_blocks(document):
    wrong = []
    for line, mark, text in blocks(document):
        if not mark:
            wrong.append(f"{document.name}:{line}: not marked")
        elif mark.split()[0] not in ("archive", "repository", "setup"):
            if mark not in PROGRAMS:
                wrong.append(f"{document.name}:{line}: no test runs {mark}")
            elif "\n" + text not in "\n" + (ROOT / mark).read_text():
                wrong.append(f"{document.name}:{line}: is not in {mark}")
    return wrong


@pytest.mark.parametrize("document", DOCUMENTS, ids=lambda path: path.stem)
def test_every_block_is_cut_from_a_program_that_is_run(document):
    assert not wrong_blocks(document)
    assert not re.search(r"^[ \t>]+```", document.read_text(), re.M), "a block that is not at the start of a line is not seen"
    text = re.sub(r"^```.*?^```$", "", document.read_text(), flags=re.M | re.S)
    assert "~~~" not in text and not re.search(r"\n\n    \S", text), "a block without a mark"


def test_a_block_that_differs_is_noticed(tmp_path):
    copy = tmp_path / "copy.md"
    good = "<!-- examples/first.a -->\n```\n        jsr caissa_go                   ; the engine thinks for White, and plays\n```\n"
    for text, wrong in ((good, 0), (good.replace("jsr", "jmp"), 1), (good.replace("caissa_go ", "caissa_go"), 1),
                        (good.replace("        jsr", "jsr"), 1), (good.replace("first.a", "other.a"), 1), (good[26:], 1)):
        copy.write_text("\n" + text)
        assert len(wrong_blocks(copy)) == wrong, text


def anchors(text):
    """As GitHub makes them."""
    return {re.sub(r"[^\w\- ]", "", line.lstrip("#").strip().lower()).replace(" ", "-")
            for line in text.splitlines() if re.match(r"#+ ", line)}


def test_every_link_leads_somewhere():
    for document in [*DOCUMENTS, ROOT / "docs/TESTING.md"]:
        for target in re.findall(r"\]\(([^)]+)\)|(?:href|src)=\"([^\"]+)\"", document.read_text()):
            target = "".join(target)
            if own := re.match(r"https://github\.com/barryw/caissa/(?:tree|blob)/main/(.+)", target):
                assert (ROOT / own[1]).exists(), (document.name, target)
            elif not target.startswith("https://"):
                path, _, anchor = target.partition("#")
                there = document.parent / path if path else document
                assert there.exists(), (document.name, target)
                assert not anchor or anchor in anchors(there.read_text()), (document.name, target)
                assert str(there.resolve().relative_to(ROOT)) in CONTENT, (document.name, target)      # it is in the archive, too


def test_the_tables_have_every_name_of_the_header():
    """Entries, fields, statuses, events and the rest, with their numbers."""
    api = (ROOT / "docs/API.md").read_text()
    header = (ROOT / "src/include/caissa_core.h").read_text()
    for name, value in re.findall(r"#define CAISSA_([A-Z_]+) +(0x[0-9A-F]+)$", header, re.M):
        if name.lower() in api and int(value, 16) < 0x5FFD and name not in ("BASE", "NONE", "ROOK", "BISHOP", "KNIGHT"):
            assert re.search(rf"\| `\${int(value, 16):0{4 if int(value, 16) > 0xFF else 2}X}` \| `{name.lower()}` \|", api), name
    entries = re.findall(r"^\| `\$[0-9A-F]+` \| `(\w+)` \|", api, re.M)
    assert len(entries) == len(set(entries)) == 27
    for name, place in re.findall(r"CAISSA_AT\((\w+), (\d+)\);", header):
        assert re.search(rf"\| {place} \| `{name}` \|", api), name
    for name, value in re.findall(r"^    CAISSA_(?:EVENT_)?([A-Z_]+) = (\d+)", header, re.M):
        if name not in "PNBRQK" and name != "BLACK":
            assert re.search(rf"\| {value} \| `(CAISSA_)?(EVENT_)?{name}` \|", api), name


def test_the_bounds_and_statuses_of_the_calls():
    """The bounds are those that the simulator holds the core to. The statuses that a command shares with others are what its
    call of `begin` tests: is there a position, and does the game go on."""
    api = (ROOT / "docs/API.md").read_text()
    bounds = re.findall(r'\{ "(\w+)", (\d+) \}', (ROOT / "tools/sim/core_sim.c").read_text())
    assert len(bounds) == 6
    for name, bound in bounds:
        assert re.search(rf"^\|[^|]*`{name}`[^|]*\| {int(bound):,} \|", api, re.M), name
    source = (ROOT / "src/game.s").read_text()
    own = {"from_fen": {1}, "from_board": {1}, "play": {2, 7}, "back": {3}, "go": {5}, "hint": {5}, "move_now": {9}, "cancel": {9},
           "read_text": {2}, "ponder": {5, 10}, "reply": {9, 10}}
    rows = re.findall(r"^\| `\$58\w\w` \| `(\w+)` \|.*\| ([\d ]+) \|$", api, re.M)
    assert len(rows) == 18
    for name, statuses in rows:
        shared = set()
        if name not in ("move_now", "cancel", "write_text", "read_text", "reset", "reply"):
            tests = re.search(rf"^{name}:.*?ldx #(\d)\n        jsr begin$", source, re.M | re.S)[1]
            shared = {8} | [set(), {4}, {4, 6}][int(tests)]
        assert set(map(int, statuses.split())) == {0} | shared | own.get(name, set()), name


# ---- README.md ----

def summary():
    """The rows of the table of matches in docs/RESULTS.md."""
    text = (ROOT / "docs/RESULTS.md").read_text()
    return re.findall(r"^\| (.+) \| (.+) \|$", text[:text.index("The mean depth was")], re.M)[1:]


def facts():
    """What README.md says with numbers, each made here out of the file that it comes from."""
    results, api = (ROOT / "docs/RESULTS.md").read_text(), (ROOT / "docs/API.md").read_text()
    integration = (ROOT / "docs/INTEGRATION.md").read_text()
    network, header = (ROOT / "model/eval_curve.c").read_text(), (ROOT / "src/include/caissa_core.h").read_text()
    pipeline = (ROOT / ".woodpecker.yml").read_text()
    floor = json.loads((ROOT / "tests/coverage.json").read_text())["floor"]
    size, sha = (BUILD / "core.bin").stat().st_size, re.search(r"IMAGE_SHA256: (\w+)", pipeline)[1]
    book = (ROOT / "src/book.bin").read_bytes()

    def one(pattern, text=results):
        found = re.search(pattern, text)
        assert found, pattern
        return found.groups()

    low, high = one(r"At 3 minutes a move on a C64: between about (\d+) and (\d+)")
    slow, fast = one(r"At 14 million cycles \(14 s\) a move: between about (\d+) and (\d+)")
    assert int(low) < 2200 < int(high) and "The scale is good to about 100." in results
    screen = one(r"Seconds with the screen off; with it on (\d) to (\d)% more")
    a_nodes = one(r"Caïssa completed ([\d.]+) half-moves and ([\d,]+) positions a move in the mean at 15 s, ([\d.]+) and ([\d,]+) at about 3 minutes")
    leo, = one(r"\*\*LEO thinks with its screen on\*\*, which it cannot switch off and which takes about ([\d.]+%) of its cycles")
    games, = one(r"no measurable gain or loss, .*?, ([\d,]+) games")
    inputs, units = one(r"Inputs: (\d+) per side", network)[0], one(r"Hidden layer: (\d+) units per side", network)[0]
    credit, = one(r"\*\*Not the product's level 244\*\*: with the credit the C64 would have asked for about (\d+) s a move")
    commands = len(re.findall(r"^\| `\$58[0-9A-F]{2}` \|", api, re.M))
    bare = len(re.findall(r"^\| `\$[01][0-9A-F]` \| `\w+` \|", api, re.M))
    events = len(re.findall(r"^    CAISSA_EVENT_\w+ = \d+", header, re.M))
    assert "**The opening book**: no measurable gain or loss" in results and "Intervals are 95%, by pairs of games:" in results
    assert bare == 9 and size == 24 * 1024 and 2000 < len(book) <= 2048 and "about five times the C64's clock rate" in results
    memory = [f"| {row}" for row in ("`$0002`-`$005A` | 89 |", f"`$2000`-`$7FFF` | {size:,} |", "`$8000`-`$8FFF` | 4,096 |",
                                     "`$9000`-`$9FFF` | 4,096 |")]
    assert all(row in integration for row in memory)
    return [
        *memory, f'alt="version {VERSION}"', f'alt="engine coverage {floor["instructions"]}%"',
        f'alt="engine {size // 1024} KB of 6502 code and data"',
        f"{size // 1024} KB of code and data, 4 KB of working memory, and a table of 4 KB, 2 KB or none",
        f"the tests run {floor['instructions']}% of its instructions",
        f"between about {low} and {high} at 3 minutes a move**: around 2200, give or take 100",
        f"At 14 seconds a move it is between about {slow} and {fast}.", f"needs {screen[0]} to {screen[1]}% more",
        f"takes about {leo} of its cycles",
        f"{a_nodes[1]} positions a move at 15 seconds, {a_nodes[0]} half-moves deep in the mean, and {a_nodes[3]} at about 3 minutes, {a_nodes[2]} deep",
        f"{int.from_bytes(book[:2], 'little')} positions in 2 KB", f"In a test of {games} games",
        f"{inputs} inputs and {units} hidden units for each side", f"{commands} commands and one hook that hears of {events} kinds",
        "`$0801` to `$1FFF` and `$C000` to `$CFFF`", "2 KB or none is possible", "an NMOS 6502, 6510 or 8500",
        f"The engine of version {VERSION} comes out", f"Its SHA-256 is `{sha}`",
        f"less than {floor['instructions']}% of", f"less than {floor['branch ways']}% of",
        f"/llvm-mos-sdk/releases/download/{one(r'llvm-mos-sdk/releases/download/(v[0-9.]+)/', pipeline)[0]}/", "the 95% interval",
        # What must stand beside the scores.
        "**This is not a FIDE rating.** Caïssa has played programs, not rated people.", "**Nothing was played on a real C64.**",
        "at about five times the C64's clock rate. Its time credit gives it more time still",
        "The two equal matches are without that credit.",
        f"With it, as the card is sold, the C64 would have asked the card for about {credit} s a move at level 244, so 86.75% is no result against that level as sold.",
        "the times are equal with Caïssa's screen off", "**The clock was kept outside the engine.**",
        "**Caïssa had no opening book and did not think on the opponent's time.**", "All the opponents can, but we switched it off, so these are not always the settings they start with",
        "Caissa 5.2 played with its screen on, too.", "Of Caissa 5.2 we have seen no book.",
        "**The games against Colossus and Caissa 5.2 were not all played out.**", "the longest against Caissa 5.2",
        "ahead by a rook for ten half-moves won", "Nine more calls are for a program"]


def test_the_scores_of_the_readme_are_those_of_the_results():
    """Opponent, time, games, score and interval of every row; and no match of the delivered engine is left out in silence."""
    ours = summary()
    assert len(ours) == 14
    readme, used = (ROOT / "README.md").read_text(), []
    rows = re.findall(r"^\| (.+) \| \*\*([\d.]+%)\*\*<br>([\d.]+–[\d.]+%) \| (.+) \| (\d+) \|$", readme, re.M)
    assert len(rows) == readme.count("–") == 13
    for opponent, score, interval, time, games in rows:
        interval = interval.replace("–", "% to ")
        (n, text, note), = [(n, text, note) for n, (text, note) in enumerate(ours) if text.startswith(f"**{score}** ({interval}) against ")]
        used.append(n)
        assert f"{games} games" in text, opponent
        card = "The Final ChessCard" in opponent
        assert opponent.split(",")[0].split(" with")[0].replace(" Chess 4.0", "") in text or card and "the same card" in text, opponent
        for number in re.findall(r"[\d.]+(?: million cycles| minutes| s\b| hours| an hour| moves)?", f"{time} {opponent}".replace("4.0", "")):
            assert number in text or number in "15" and card, (opponent, number)
        assert ("UNEQUAL" in text) == ("with its time credit" in opponent), opponent
        assert ("strongest" in text) == ("strongest" in opponent) and ("tournament level" in text) == ("tournament level" in opponent)
        assert ("16 MB REU" in text) == ("16 MB REU, Caïssa without" in opponent)
    left_out, = set(range(14)) - set(used)
    assert "**Caïssa without a clock**" in ours[left_out][0] and "one more against Quirkafleeg, in which Caïssa had no clock" in readme


def test_the_chart_shows_the_scores_of_the_readme():
    """Its number, the length of its bar and both ends of its interval, for each match: 0% is at 232, and 1% is 4.2 wide."""
    chart, readme = (ROOT / "docs/strength.svg").read_text(), (ROOT / "README.md").read_text()
    rows = re.findall(r"\| \*\*([\d.]+)%\*\*<br>([\d.]+)–([\d.]+)% \|", readme)
    bars = re.findall(r'class="b" d="M232 \d+H([\d.]+)a4.*?class="i" d="M([\d.]+) .*?class="j" d="M[\d.]+ \d+H([\d.]+)M.*?class="v">([\d.]+)%<', chart)
    assert len(bars) == len(rows) == 13
    for (score, low, high), (end, left, right, says) in zip(sorted(rows), sorted(bars, key=lambda bar: bar[3])):
        assert says == score
        for place, percent in (float(end) + 4, score), (left, low), (right, high):
            assert abs(float(place) - 232 - 4.2 * float(percent)) < 0.06, score


def test_every_other_number_of_the_readme_has_a_source(built):       # noqa: F811
    text = (ROOT / "README.md").read_text()
    text = re.sub(r"^\|[^\n]*–[^\n]*\|$|^```.*?^```$", lambda block: "\n".join(re.findall(r"https://\S+releases/download\S+", block[0])),
                  text, flags=re.M | re.S)
    text = re.sub(r"\bPlus/4( with 64 KB)?|\bcaissa-plus4\.d64", "", text)     # names, too
    for fact in facts():
        assert fact in text, fact
    for fact in sorted(facts(), key=len, reverse=True):
        text = text.replace(fact, "")
    # Names, which are no measurements.
    text = text.replace("[Caissa 5.2](https://archive.org/details/Caissa_1986_Dynamics_de)", "")
    text = re.sub(r"\b(C64|Commodore 64|x64sc|mos-c64-clang|6502|6510|sim6502|65SC02|caissa\.d64|version \d+\.\d+\.\d+|E2E4|E7E8Q|G1E2|2-Clause|Python 3|python3\S*|cc65|ca65|SHA-256"
                  r"|Apache 2\.0|MADE:? I3 / E4|Opus 5\.6|Sonnet 5\.6|in 2026|LOAD\"CHESS\",8)|-j4|width=\"\d+\"|llvm-mos-macos", "", text)
    assert not re.findall(r".{0,30}\d.{0,30}", text)


def test_the_badges_and_the_targets_of_the_readme():
    readme, makefile = (ROOT / "README.md").read_text(), (ROOT / "Makefile").read_text()
    badges = dict(re.findall(r'src="(docs/badge-\w+\.svg)" alt="([^"]+)"', readme))
    assert badges.keys() == {f"docs/{path.name}" for path in (ROOT / "docs").glob("badge-*.svg")}
    for path, says in badges.items():                   # what they say is held by facts(), and by LICENSE
        badge = (ROOT / path).read_text()
        assert f'aria-label="{says}"' in badge and f"<title>{says}</title>" in badge
        assert " ".join(re.findall(r">([^<>]+)</text>", badge)) == says
    assert "license BSD 2-Clause" in badges.values() and (ROOT / "LICENSE").read_text().startswith("BSD 2-Clause License\n")
    targets = set(re.findall(r"`?make (?:-j4 )?([a-z][a-z-]+)", re.sub(r"[^`\n]*You need git, make.*", "", readme)))
    assert {"run", "test", "test-fast", "release", "image", "game", "version", "lint"} <= targets
    for target in targets - {"s", "it"}:
        assert re.search(rf"^{target}:", makefile, re.M), target


# ---- the commands ----

HAVE = {"acme": lambda: shutil.which("acme"), "cl65": lambda: shutil.which("cl65"),
        "java": lambda: shutil.which("java") and os.path.exists(KICKASS), "python3": lambda: True,
        "mos-c64-clang": lambda: os.path.exists(CC64), "c1541": lambda: shutil.which("c1541"),
        "petcat": lambda: shutil.which("petcat"), "x64sc": lambda: None}
COMMANDS = [(document, *block) for document in DOCUMENTS if document.exists() for block in blocks(document)
            if (block[1] or "").split()[0:1] in (["archive"], ["repository"])]


@pytest.mark.parametrize("document, line, mark, text", COMMANDS, ids=[f"{d.stem}:{line}" for d, line, *_ in COMMANDS])
def test_every_command_works(released, document, line, mark, text):     # noqa: F811
    """As it stands, in the unpacked archive or in a copy of the repository. VICE is not started: those lines are left out."""
    place, *tools = mark.split()
    missing = [tool for tool in tools if tool != "x64sc" and not HAVE[tool]()]
    if missing:
        pytest.skip(f"not here: {', '.join(missing)}")
    where = released / "unpacked" / f"caissa-{VERSION}" if place == "archive" else released
    started = [where / name for name in re.findall(r"-autostart ([\w./-]+)", text)]
    for path in started:
        if str(path.relative_to(where)) not in CONTENT:         # else it came with the archive
            path.unlink(missing_ok=True)
    script = "\n".join(line for line in text.splitlines() if not line.startswith("x64sc ")).replace("KickAss.jar", f"'{KICKASS}'")
    ran = subprocess.run(["sh", "-e", "-c", script], cwd=where, capture_output=True, text=True,
                         env={**os.environ, "PATH": f"{os.environ['PATH']}:{os.path.dirname(CC64)}"})
    assert ran.returncode == 0, ran.stdout + ran.stderr
    assert all(path.exists() for path in started), ran.stdout


# ---- the programs ----

@pytest.fixture(scope="module")
def built():
    """The engine and its names, in build/6502."""
    made = make("image", "relocatable", "headers")
    assert made.returncode == 0, made.stdout + made.stderr


def assemble(source, directory, *options):
    """The .prg, without what it loads itself, and its labels."""
    if not shutil.which("acme"):
        pytest.skip("acme is not here")
    out, labels = directory / "out.prg", directory / "labels"
    subprocess.run(["acme", "-I", BUILD, "-f", "cbm", "-l", labels, *options, "-o", out, ROOT / source], check=True)
    return out.read_bytes(), {name: int(value, 16) for name, value in re.findall(r"^\s*(\w+)(?:\+\d)?\s*= \$(\w+)", labels.read_text(), re.M)}


@pytest.fixture(scope="module")
def library(tmp_path_factory):
    out = tmp_path_factory.mktemp("c64") / "c64.so"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c99", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                    ROOT / "tests/c64.c", ROOT / "tools/sim/nmos6502.c", ROOT / "tools/sim/cpu6502.c", "-o", out], check=True)
    library = ctypes.CDLL(str(out))
    library.memory.restype = ctypes.POINTER(ctypes.c_uint8 * 65536)
    library.output.restype = ctypes.c_char_p
    library.cycles.restype = ctypes.c_uint64
    library.run.argtypes = [ctypes.c_uint16, ctypes.c_uint64]
    library.interrupts_after.argtypes = library.next_interrupt_after.argtypes = [ctypes.c_uint64]
    return library


def begin(library, program, others=()):
    """The program is loaded, and runs from its SYS on. others: (address, bytes) that lie in memory already."""
    memory = library.memory().contents
    ctypes.memset(memory, 0xAA, 65536)
    ctypes.memset(memory, 0, 0x100)
    for address, data in ((int.from_bytes(program[:2], "little"), program[2:]), *others,
                          (0xFFBA, b"\x60"), (0xFFBD, b"\x60"), (0xFFD5, b"\x18\x60"), (0xFFD8, b"\x18\x60")):
        ctypes.memmove(ctypes.byref(memory, address), data, len(data))
    library.start(2061)
    return memory


def begin_from_basic(library, program):
    """Its RTS to BASIC leads to a store at $03F0 here, and then to a loop."""
    memory = begin(library, program)
    memory[0x01FE], memory[0x01FF] = 0xFF, 0x03
    memory[0x0400:0x0406] = [0x8D, 0xF0, 0x03, 0x4C, 0x03, 0x04]
    library.stack(0xFD)
    return memory


def printed(library, program):
    begin_from_basic(library, program)
    assert library.run(0x03F0, 100_000_000), library.output()
    return library.output().decode()


@pytest.mark.parametrize("assembler", ["acme", "kickass", "ca65"])
def test_the_first_program(built, library, tmp_path, assembler):
    """All three assemblers make the same file of it, and it prints a move that White has."""
    usual, _ = assemble("examples/first.a", tmp_path)
    out = tmp_path / "other.prg"
    if assembler == "kickass":
        if not HAVE["java"]():
            pytest.skip("KickAssembler is not here: KICKASS= is its .jar")
        shutil.copy(ROOT / "examples/first.asm", tmp_path)
        subprocess.run(["java", "-jar", KICKASS, tmp_path / "first.asm", "-libdir", BUILD, "-o", out], check=True, capture_output=True)
        assert out.read_bytes() == usual
    elif assembler == "ca65":
        if not HAVE["cl65"]():
            pytest.skip("ca65 is not here")
        shutil.copy(ROOT / "examples/first.s", tmp_path)
        subprocess.run(["cl65", "-t", "none", "-Wl", "-D__STACKSTART__=65535", "--asm-include-dir", BUILD, "--bin-include-dir",
                        BUILD, "-o", out, tmp_path / "first.s"], check=True)
        assert out.read_bytes() == usual
    else:
        text = printed(library, usual)
        assert chess.Move.from_uci(text.lower()) in chess.Board().legal_moves


def compiled(source, out):
    if not os.path.exists(CC64):
        pytest.skip("mos-c64-clang is part of the llvm-mos SDK, which is not here")
    subprocess.run([CC64, "-Os", "-Wall", "-Wextra", "-Werror", "-mlto-zp=0", f"-I{ROOT}/src/include", source, "-l:save-basic.o", "-lexit-custom", "-o", out], check=True)
    return out.read_bytes()


@pytest.mark.parametrize("call, why, played", [("caissa_move_now()", 4, 1), ("caissa_cancel()", 6, 0),
                                               ("(caissa_cancel(), caissa_move_now())", 6, 0),
                                               ("(caissa_move_now(), caissa_cancel())", 6, 0)])
def test_the_first_program_in_c_and_the_two_calls_that_end_a_search(built, library, tmp_path, call, why, played):
    source = tmp_path / "first.c"
    text = (ROOT / "examples/first.c").read_text()
    assert "caissa_move_now()" in text
    source.write_text(text.replace("caissa_move_now()", call))
    memory = begin(library, compiled(source, tmp_path / "first.prg"), [(0x2000, (BUILD / "core.bin").read_bytes())])
    for _ in range(1000):
        library.run(0, 100_000)
        if b"\r" in library.output() or b"\n" in library.output():
            break
    block = bytes(memory[0x2040:0x2080])
    assert block[0] == 0 and block[41] == why and block[50] == played and block[27] >= 3
    assert chess.Move.from_uci(re.search(r"\w{4}", library.output().decode())[0].lower()) in chess.Board().legal_moves


def test_the_engine_placed_by_a_program(built, library, tmp_path):
    """In the map of the document: its table and working memory under BASIC, and the clock of an interrupt ends the search."""
    program, labels = assemble("examples/placed.a", tmp_path)
    assert labels["place"] + 376 < 0x4000 and len(program) - 2 + 0x0801 == 0x4000 + (BUILD / "caissa.rel").stat().st_size
    memory = begin_from_basic(library, program)
    memory[0xC000:0xD000] = [0xAA] * 0x1000
    library.interrupts_after(9000)
    assert library.run(labels["time"], 100_000_000)     # placed
    began = library.cycles()
    assert library.run(0x03F0, 100_000_000), library.output()
    assert 119 * 16421 < library.cycles() - began < 120 * 16421 + 400_000
    assert chess.Move.from_uci(library.output().decode().lower()) in chess.Board().legal_moves
    assert memory[0x4040 + 41] == 4 and memory[0x01] == 0x37    # move_now has ended it
    assert bytes(memory[0xC000:0xD000]) == b"\xAA" * 0x1000


def test_the_sizes_that_the_documents_name(built):
    text = (ROOT / "docs/INTEGRATION.md").read_text()
    for name in "place.bin", "core.bin", "caissa.rel":
        assert re.search(rf"\b{(BUILD / name).stat().st_size:,}\b", text), name


# ---- the game ----

class Play:
    """examples/game.a, played by its keys."""

    def __init__(self, library, program, labels, first=9000):
        self.library, self.at = library, labels
        self.memory = begin(library, program)
        self.memory[0x0286] = 14
        library.interrupts_after(first)
        self.run(lambda: self.word("caissa_log_max") == 1000 and self["running"] == WHITE, "the beginning")

    def __getitem__(self, name):
        return self.memory[self.at[name]]

    def __setitem__(self, name, value):
        self.memory[self.at[name]] = value

    def word(self, name, offset=0):
        at = self.at[name] + offset
        return self.memory[at] | self.memory[at + 1] << 8

    def set_word(self, name, value, offset=0):
        self.memory[self.at[name] + offset], self.memory[self.at[name] + offset + 1] = value & 0xFF, value >> 8

    def run(self, true, what, step=2000, cycles=200_000_000):
        end = self.library.cycles() + cycles
        while not true():
            if self.library.cycles() >= end:
                pytest.fail(f"{what} does not come: {self.row(13)}, {self.row(14)}")
            self.library.run(0, step)

    def type(self, keys):
        for key in keys:
            self.run(lambda: self.memory[0xC6] < 10, "room for a key")
            self.memory[0x0277 + self.memory[0xC6]] = ord(key)
            self.memory[0xC6] += 1

    def row(self, row):
        text = bytes(self.memory[0x0400 + 40 * row:0x0428 + 40 * row])
        return "".join(chr(c + 64) if c < 32 else chr(c) if c < 64 else "?" for c in text).strip()

    def shown(self):
        pieces = {}
        for square in chess.SQUARES:
            c = self.memory[0x0401 + 40 * (8 - chess.square_rank(square)) + chess.square_file(square)]
            if c != ord("."):
                pieces[square] = chess.Piece.from_symbol(chr((c & 0x7F) + 64) if c < 128 else chr((c & 0x7F) + 64).lower())
        return pieces

    def quiet(self):
        """It has obeyed all keys, and no search but that on the player's time runs."""
        for _ in range(20):
            self.library.run(0, 5000)
        self.run(lambda: not self.memory[0xC6] and not self["wish"], "the end of the keys")


@pytest.fixture(scope="module")
def program(built, tmp_path_factory):
    program, labels = assemble("examples/game.a", tmp_path_factory.mktemp("game"))
    return program, labels


@pytest.fixture
def play(library, program):
    return Play(library, *program)


def move_of(play):
    """The last in the log."""
    at = play.at["log"] + 2 * play.word("caissa_log_count") - 2
    start, end = play.memory[at], play.memory[at + 1]
    return chess.square(start & 7, start >> 4), chess.square(end & 7, end >> 4 & 7)


def follow(play, board):
    """The move that has come is legal, and the screen shows the position after it."""
    start, end = move_of(play)
    move, = [m for m in board.legal_moves if (m.from_square, m.to_square) == (start, end) and m.promotion in (None, chess.QUEEN)]
    board.push(move)
    return move


def test_people_play_every_kind_of_move(play):
    play["computer"] = 0
    memory = play.at["computer"]
    play.memory[memory + 1] = 0
    board = chess.Board()
    line = "e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 h7h5 f1e2 h5h4 e1g1 h4h3 d6c7 h3g2 c7b8n g2f1".split()
    for n, text in enumerate(line):
        play.type(text[:4].upper() + "\r")
        if len(text) == 5:
            play.run(lambda: "WHICH PIECE" in play.row(14), "the question")
            play.type("X" + text[4].upper())
        elif text == "g2f1":
            play.run(lambda: "WHICH PIECE" in play.row(14), "the question")
            play.type("Q")
            text += "q"
        board.push_uci(text)
        play.run(lambda: play.word("caissa_number") == n + 1, text)
        play.quiet()
        assert play.shown() == board.piece_map(), text
        assert play["running"] == (WHITE if board.turn else BLACK)
    assert board.is_check() and play.row(14) == "CHECK"
    play.type("E2E4\r")
    play.run(lambda: play.row(14) == "NOT A MOVE", "no move")
    play.type("E9\r")
    play.quiet()
    # Every one of them back, castling, en passant and promotion too.
    while board.move_stack:
        play.type(F3)
        board.pop()
        play.run(lambda: play.word("caissa_number") == len(board.move_stack), "back")
        play.quiet()
        assert play.shown() == board.piece_map()


def uci(move):
    """As the screen has it."""
    return move.uci().upper()


def test_no_key_is_lost_while_moves_are_taken_back(play):
    """`back` sends ticks, too. The keys that come meanwhile are for the loop: commands, and the letters of a move."""
    play["computer"] = play.memory[play.at["computer"] + 1] = 0
    line = ["G1F3", "G8F6", "F3G1", "F6G8", "E2E4", "E7E5", "D2D4", "D7D5"]
    for text in line:
        play.type(text + "\r")
    play.run(lambda: play.word("caissa_number") == len(line), "the moves")
    play.quiet()
    play.type(F3 * 4 + "D2D3\r")
    play.run(lambda: play.row(11) == "D2D3", "the move")
    play.quiet()
    assert play.word("caissa_number") == 5


def test_the_last_move_is_shown_after_taking_back(play):
    """From the log: castling, en passant and a promotion too. A queen in it is not told from a move without a promotion."""
    play["computer"] = play.memory[play.at["computer"] + 1] = 0
    board = chess.Board()
    for text in "e2e4 a7a6 e4e5 d7d5 e5d6 g8f6 g1f3 h7h5 f1e2 h5h4 e1g1 h4h3 d6c7 h3g2 c7b8n g2f1q g1f1".split():
        board.push_uci(text)
        play.type(text.upper() + "\r")
        play.run(lambda: play.word("caissa_number") == len(board.move_stack), text)
        play.quiet()
        assert play.row(11) == text.upper()
    while board.move_stack:
        play.type(F3)
        board.pop()
        play.run(lambda: play.word("caissa_number") == len(board.move_stack), "back")
        play.quiet()
        assert play.row(11) == (uci(board.peek()).rstrip("Q") if board.move_stack else ""), board


def test_taking_back_against_the_computer(play):
    """Its move and the player's. If only its own first move is there, that one, and it begins again."""
    play.type("+++E2E4\r")                             # one half-move deep
    play.run(lambda: play.word("caissa_number") == 2, "the answer")
    play.type(F3)
    play.run(lambda: play.word("caissa_number") == 0, "the beginning")
    play.quiet()
    assert play.word("caissa_log_count") == 0 and play.shown() == chess.Board().piece_map()
    assert play.row(13) == "WHITE TO MOVE"


def test_the_best_move_on_the_screen_is_the_one_played(play):
    """The final move may be another one than that of the last report."""
    play.type(F2)                                       # two computers
    for n in range(40):
        play.run(lambda: play["running"] == (BLACK if n % 2 else WHITE) and play.word("time") > 9, "a search", step=100)
        play.set_word("time", 20 + n % 7)
        play.run(lambda: play.word("caissa_number") == n + 1, "the move", step=100)
        play.run(lambda: play.row(11)[:4] == uci(chess.Move(*move_of(play))), "its text", step=100)
        assert play.row(12)[:4] == play.row(11)[:4], n


def test_mate_and_a_draw_and_resigning(play):
    play.type(F4)
    for text in ("F2F3", "E7E5", "G2G4", "D8H4"):
        play.type(text + "\r")
    play.run(lambda: play.row(14) == "CHECKMATE", "mate")
    assert play.row(13) == "BLACK WINS" and play["running"] == NONE
    play.type(F5)
    play.run(lambda: play.row(13) == "WHITE TO MOVE" and not play.word("caissa_number"), "a new game")
    for text in ("G1F3", "G8F6", "F3G1", "F6G8") * 2:
        play.type(text + "\r")
    play.run(lambda: play.row(14) == "THE SAME POSITION THREE TIMES", "a draw")
    assert play.row(13) == "A DRAW"
    play.type(F5)
    play.run(lambda: play.row(13) == "WHITE TO MOVE", "a new game")
    play.type(F7)
    play.run(lambda: play.row(14) == "RESIGNED", "the end")
    assert play.row(13) == "BLACK WINS"


def test_only_a_person_resigns(play):
    """Also while the computer thinks; between two computers nobody does."""
    play.type("+++" + F2)
    play.run(lambda: play.word("caissa_number") >= 3, "some moves")
    play.type(F7)
    number = play.word("caissa_number")
    play.run(lambda: play.word("caissa_number") >= number + 3, "more moves")
    assert play["caissa_result"] == 0


def test_the_computer_answers_by_its_level_and_its_clock(play):
    """5 seconds; then a share of the clock, whatever is left of it; and SPACE ends it at once."""
    board = chess.Board()
    play.type("E2E4\r")
    play.run(lambda: play.word("caissa_number") == 1, "the move")
    began = play.library.cycles()
    board.push_uci("e2e4")
    play.run(lambda: play.word("caissa_number") == 2, "the answer")
    assert 299 * 16421 < play.library.cycles() - began < 300 * 16421 + 400_000 and play["caissa_why"] == 4
    follow(play, board)
    play.quiet()
    assert play.shown() == board.piece_map() and play["ahead"]                     # and it goes on thinking
    play.type("++")                                                                     # 3, and by the clock
    play.quiet()
    assert play["level"] == 0
    for left, most in ((36000, 1123), (3000, 91), (40, 1), (3, 3)):
        play.set_word("clock", left, 2)                 # that of Black, which stands
        move = next(m for m in board.legal_moves if not board.is_capture(m) and not m.promotion)
        play.type(move.uci().upper() + "\r")
        board.push(move)
        play.run(lambda: play["running"] == BLACK, "its turn")
        began = play.library.cycles()
        play.run(lambda: play["running"] != BLACK, "the answer", step=200)
        assert play.library.cycles() - began < (most + 1) * 16421 + 400_000
        play.quiet()
        if play["caissa_result"]:
            assert left == 3 and play.row(14) == "ON TIME"
            break
        follow(play, board)


def test_the_share_of_the_clock(play):
    """What by_clock makes of it, for the moments that matter."""
    play.type("+++")
    play.quiet()
    for left, share in ((36000, 1123), (65535, 2046), (92, 1), (91, 1), (60, 1), (59, 1), (3, 1), (124, 2), (316, 8)):
        play.set_word("clock", left)
        play.memory[0x0380:0x0386] = [0x20, play.at["by_clock"] & 0xFF, play.at["by_clock"] >> 8, 0x4C, 0x83, 0x03]
        play["caissa_side"] = 0
        play.library.go_to(0x0380)
        play.library.run(play.at["time"] + 1, 1000)
        play.library.run(0, 60)
        assert play.word("time") == share, left
        play["running"] = NONE


@pytest.mark.parametrize("key, why", [(" ", 3), (F5, None), (F7, None), (F1, None)])
def test_keys_while_it_thinks(play, key, why):
    play.type("+E2E4\r")
    play.run(lambda: play["caissa_depth_done"] >= 2 and play.word("caissa_number") == 1, "a search")
    play.type("E7E5\r")                                 # too early: it does nothing
    play.type(key)
    began = play.library.cycles()
    if key == " ":
        play.run(lambda: play.word("caissa_number") == 2, "the move")
        assert play["caissa_why"] == why
    elif key == F5:
        play.run(lambda: play.word("caissa_number") == 0 and play["running"] == WHITE, "a new game")
    elif key == F7:
        play.run(lambda: play.row(14) == "RESIGNED", "the end")
        assert play.row(13) == "BLACK WINS"
        return
    else:
        play.type(" ")
        play.run(lambda: re.fullmatch(r"[A-H][1-8][A-H][1-8]", play.row(15).upper()), "a hint")
        assert play.word("caissa_number") == 1
    assert play.library.cycles() - began < 1_500_000
    play.quiet()


def test_move_now_in_the_first_moments_of_go(library, program):
    """The order is too early for the search, and the interrupt repeats it; an old one ends no other search."""
    searches = set()
    for first in range(1, 700, 23):
        play = Play(library, *program)
        play["computer"], play["level"] = 1, 3
        play.type("A")                                  # the search on the player's time ends, and the loop goes to go
        library.run(0, 1)
        play.run(lambda: play["now"] == 0 and play.word("time") > 1000, "the search", step=50)
        play.set_word("time", 1)
        library.next_interrupt_after(first)
        began = library.cycles()
        play.run(lambda: play.word("caissa_number") == 1, "the move")
        assert library.cycles() - began < 500_000
        assert play["caissa_why"] == 4
        searches.add(play.word("caissa_nodes_done"))
        play["computer"] = 0
    assert searches


def test_an_old_order_is_not_for_the_next_search(play):
    play.type(F4)                                       # two people: no search runs
    play.quiet()
    play["now"] = 1
    play.library.run(0, 100_000)
    assert play["now"]                                  # nobody has taken it
    play.type(F2)
    play.library.run(0, 3_000_000)
    assert play.word("caissa_number") == 0 and play["caissa_depth_done"] and not play["now"]


def test_a_clock_falls_at_any_moment(library, program):
    """Also between the end of the search and the event turn. The side that thought has lost."""
    numbers = []
    for moment in (*range(0, 5_000_000, 700_000), *range(4_900_000, 5_020_000, 4_000)):
        play = Play(library, *program)
        play.type("E2E4\r")
        play.run(lambda: play["running"] == BLACK, "its turn", step=100)
        library.run(0, moment)
        if play["running"] != BLACK:
            continue                                    # it has moved
        play.set_word("clock", 1, 2)
        library.next_interrupt_after(1)
        play.run(lambda: play["caissa_result"] or play["running"] == WHITE and play.word("clock", 2), "the end")
        if not play["caissa_result"]:
            continue                                    # it has moved before the interrupt came
        assert (play["caissa_result"], play["caissa_game_state"]) == (RESULT_WHITE, 9)
        play.quiet()
        assert play.row(13) == "WHITE WINS" and play.row(14) == "ON TIME" and play["running"] == NONE
        numbers.append(play.word("caissa_number"))
    assert set(numbers) == {1, 2}                       # before its move, and after it


def test_a_game_saved_and_loaded(play):
    play["computer"], play.memory[play.at["computer"] + 1] = 0, 0
    board = chess.Board()
    for text in "e2e4 d7d5 e4d5 c7c6 d5c6 a7a6 c6b7 a6a5 b7a8r e7e5 g1f3 f8c5 f1e2 g8e7 e1g1 e8g8".split():
        play.type(text[:4].upper() + (text[4:].upper()) + "\r")
        board.push_uci(text)
        play.run(lambda: play.word("caissa_number") == len(board.move_stack), text)
    play.type(F6)
    play.quiet()
    size = 2 + 2 * len(board.move_stack)
    saved = bytes(play.memory[0xC000:0xC000 + size])
    assert saved[0] == len(board.move_stack) and play.word("pointer") == 0xC000
    play.type(F5)
    play.run(lambda: not play.word("caissa_number"), "a new game")
    play.quiet()
    play.memory[0xC800:0xC800 + size] = list(saved)
    play.type(F8)
    play.run(lambda: play.word("caissa_number") == len(board.move_stack), "the game")
    play.quiet()
    assert play.shown() == board.piece_map() and play.row(13) == "WHITE TO MOVE" and play.row(14) == ""
    play.type(F3)                                       # its log is that of the game again
    play.run(lambda: play.word("caissa_number") == len(board.move_stack) - 1, "back")
    play.quiet()
    board.pop()
    assert play.shown() == board.piece_map()
    play.memory[0xC800:0xC800 + size] = list(saved)
    play.memory[0xC800 + 7] ^= 0x10                     # a damaged one: up to the first move that is not legal
    play.type(F8)
    play.run(lambda: "NO GOOD GAME" in play.row(14), "the message")
    assert play.word("caissa_number") == 2


def test_a_clock_that_falls_while_a_game_is_loaded_is_not_that_of_the_loaded_game(play):
    play["computer"], play.memory[play.at["computer"] + 1] = 0, 0
    slow = bytes((0xA2, 0, 0xA0, 0, 0x88, 0xD0, 0xFD, 0xCA, 0xD0, 0xFA, 0x18, 0x60))        # LOAD takes about 20 jiffies
    play.memory[0xFFD5:0xFFD5 + len(slow)] = slow
    play.memory[0xC800:0xC804] = 1, 0, 0x14, 0x34       # e2e4
    play.set_word("clock", 5)
    play.type(F8)
    play.run(lambda: play.word("caissa_number") == 1, "the game")
    play.quiet()
    assert play["caissa_result"] == 0 and play["running"] == BLACK and play.row(13) == "BLACK TO MOVE"
    assert play.word("clock") == 36000                  # and it stood while the moves were played


def test_the_times_that_the_documents_name(play):
    """play in a game, and the cost of the ticks: not over what docs/RESULTS.md has as the most, and about its mean."""
    code = 0x0380

    def cycles(entry):
        address = play.at[entry]
        play.memory[code:code + 9] = [0x20, address & 0xFF, address >> 8, 0x8D, 0xF0, 0x03, 0x4C, 0x86, 0x03]
        play.library.go_to(code)
        began = play.library.cycles()
        assert play.library.run(0x03F0, 400_000_000)
        assert play.memory[0x03F0] == 0
        return play.library.cycles() - began

    play.type(F4)                                       # nobody thinks
    play.quiet()
    play.library.start(code)                            # no interrupts
    play["computer"], play["caissa_hook"], play.memory[play.at["caissa_hook"] + 1] = 0, 0, 0
    play.memory[0x0370] = 0x60                          # a hook that only returns: RTS with A as it came
    cycles("caissa_new_game")
    most, times = 0, {}
    for hook in 0, 0x03:
        play["caissa_hook"], play.memory[play.at["caissa_hook"] + 1] = 0x70, hook
        play.memory[0x0370:0x0373] = [0xA9, 0, 0x60]
        cycles("caissa_new_game")
        play["caissa_depth"], total = 4, 0
        for _ in range(12):
            total += cycles("caissa_go")
        times[bool(hook)] = total
    assert 1 < times[True] / times[False] < 1.1
    board, play["caissa_depth"] = chess.Board(), 0
    cycles("caissa_new_game")
    for n in range(120):
        move = sorted(board.legal_moves, key=str)[n * 7919 % board.legal_moves.count()]
        for name, square in ("caissa_from", move.from_square), ("caissa_to", move.to_square):
            play[name] = chess.square_rank(square) * 16 + chess.square_file(square)
        play["caissa_promotion"] = move.promotion or 0
        most = max(most, cycles("caissa_play"))
        board.push(move)
        if board.is_game_over(claim_draw=True):
            break
    assert 30_000 < most <= 122_639 and n > 20
