"""Caissa placed when it is loaded: a sample of what tests/places.py, make test-place, does in full; the maker of the
table; and the engine that plays at the places. vice_place.py runs it in VICE."""
import itertools
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import pytest

import places
from exact import ask
from places import VARIANTS, bases, compare, odd_places, python, right, sources, ways
from test_shadow import BUILD, EVAL, MADE, MODEL, POSITIONS, ROOT, make, of_the_network, symbols

import place  # noqa: E402, in tools: places.py knows the way
import relocatable  # noqa: E402


@pytest.fixture(scope="module")
def made(tmp_path_factory):
    """The files by variant, and the routine."""
    built = make("image", f"{MADE}/core_sim", MODEL.relative_to(ROOT))
    assert built.returncode == 0, built.stdout + built.stderr
    return places.files(tmp_path_factory.mktemp("files"))


@pytest.fixture(scope="module")
def machine(tmp_path_factory):
    return places.Machine(tmp_path_factory.mktemp("cpu"))


def test_placed_for_the_usual_addresses_it_is_the_image_as_delivered(made):
    files, _ = made
    image = (BUILD / "core.bin").read_bytes()
    assert python(files[0, 4], 0x2000, 0x8000, 0x9000, 2) == (0, image)
    assert place.ZERO_PAGE == places.ZERO_PAGE == symbols(BUILD / "core")["zp_end"] - symbols(BUILD / "core")["ZP"]


def test_placed_is_as_linked(made, tmp_path):
    """First and last BASE and some between, each in one of the three ways, and some ZP."""
    jobs = []
    for n, variant in enumerate(VARIANTS):
        every = bases(variant)
        for i, base in enumerate([every[0], *every[5 + n::37], every[-1]]):
            jobs.append((variant, base, *list(ways(variant, base))[(i + n) % 3], 0x02))
        jobs += [(variant, 0x2000, 0x8800, 0xC000, zp) for zp in (0x03, 0x10 + 17 * n, 0xA7)]
    assert compare(tmp_path, made[0], jobs) > 40


def test_the_routine_does_what_place_py_does(made, machine):
    """From wherever the file is, itself anywhere, with nothing else changed."""
    files, routine = made
    # An image that ends with its page, and one that does not.
    assert [place.length_of(files[book, 4]) % 256 for book in (0, 1)] == [0, 255]
    longest, seen = 0, set()
    for n, (variant, page) in enumerate(itertools.product(VARIANTS, (0x07, 0x10, 0x3A, 0x64, -1))):
        base = page << 8 if page > 0 else bases(variant)[-1]
        some = sources(files[variant], base)
        source = some[n % len(some)]
        seen.add((source > base) - (source < base))
        where = base, *list(ways(variant, base))[n % 3], (0x02, 0xA7, 0x5B)[n % 3]
        status, image, cycles = machine.place(routine, 0x0301 + n, files[variant], source, *where, block=0x40 + n)
        assert (status, image) == python(files[variant], *where) and not status, (variant, hex(source), hex(base))
        longest = max(longest, cycles)
    assert seen == {-1, 0, 1} and 900_000 < longest < 1_500_000


def test_both_refuse_what_cannot_work(made, machine):
    files, routine = made
    plain = (0, 4), 0x2000, 0x8000, 0x9000, 0x02
    named = [(plain[0], *where) for where in (
        (0x2001, 0x8000, 0x9000, 2), (0x2000, 0x8080, 0x9000, 2), (0x2000, 0x8000, 0x90FF, 2),
        (0x2000, 0x8000, 0x9000, 1), (0x2000, 0x8000, 0x9000, 0xA8), (0x0100, 0x8000, 0x9000, 2),
        (0x7100, 0x1000, 0x2000, 2), (0xE000, 0x1000, 0x2000, 2), (0x2000, 0x0100, 0x9000, 2),
        (0x2000, 0xCF00, 0x9000, 2), (0x2000, 0xDF00, 0x9000, 2), (0x2000, 0xF000, 0x9000, 2),
        (0x2000, 0x8000, 0xF000, 2), (0x2000, 0x7F00, 0x9000, 2), (0x2000, 0x8000, 0x1100, 2),
        (0x2000, 0x8000, 0x8F00, 2), (0x2000, 0x8000, 0x7100, 2))]
    assert [right(*job) for job in named] == [1, 1, 1, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4]
    seen = set()
    for variant, *where in named + list(odd_places(600, 2)):
        status = right(variant, *where)
        assert python(files[variant], *where)[0] == status, (variant, *map(hex, where))
        if status:
            assert machine.place(routine, 0x0301, files[variant], 0x0801, *where)[0] == status, (variant, *map(hex, where))
        seen.add(status)
    assert seen == {0, 1, 2, 3, 4}


def test_the_linker_has_the_same_rules(made, tmp_path):
    jobs = list(odd_places(60, 3))
    with ThreadPoolExecutor(places.WORKERS) as pool:
        linked = list(pool.map(lambda i: places.link(tmp_path / str(i), *jobs[i]) is not None, range(len(jobs))))
    assert linked == [not right(*job) for job in jobs] and 5 < sum(linked) < 55


def command(*arguments):
    done = subprocess.run([sys.executable, ROOT / "tools/place.py", *arguments], capture_output=True, text=True)
    return done.returncode, done.stderr


USUAL = "0x1000", "0x7800", "0x8800", "0x02"


def test_the_command(made, tmp_path):
    file, out = tmp_path / "file", tmp_path / "out"
    file.write_bytes(made[0][1, 4])
    assert command(file, out, *USUAL) == (0, "")
    assert out.read_bytes() == python(made[0][1, 4], 0x1000, 0x7800, 0x8800, 2)[1]
    out.unlink()
    code, said = command(file, out, "0x1000", "0x7700", "0x8800", "0x02")
    assert code == 4 and "overlap" in said and not out.exists()


def test_a_wrong_file_or_command_is_no_refused_place(made, tmp_path):
    """One line and 5, whatever is wrong, also when the place would be refused."""
    good, file, out = made[0][1, 4], tmp_path / "file", tmp_path / "out"
    bad_place = "0x1001", "0x7800", "0x8800", "0x02"
    file.write_bytes(good)
    wrong = [(file, out), (file, out, *USUAL[:3]), (file, out, *USUAL, "0x02"), (tmp_path / "none", out, *USUAL),
             (tmp_path, out, *USUAL), (file, tmp_path, *USUAL), (file, tmp_path / "none/out", *USUAL)]
    for n, bad in ((0, "$1000"), (0, "02000"), (1, ""), (2, "0x10000"), (2, "-0x100"), (3, "0x100"), (3, "-1")):
        wrong.append((file, out, *USUAL[:n], bad, *USUAL[n + 1:]))
    cut = 0, 40, 0x2C, 0x2D, 0x2E, 0x2F, 20000, 26623, 26624, 27000, len(good) - 1
    for name, data in (("text", b"something else" * 9), ("longer", good + b"\0"), ("address", b"\0\x10" + good),
                       ("header", b"CAISSA\2".rjust(39, b"\0") + bytes(6) + b"\x27\0"),       # no image, four empty lists
                       ("table", good[:26624] + b"\xFE" * 200 + good[26624:]), *((n, good[:n]) for n in cut)):
        (tmp_path / f"{name}.rel").write_bytes(data)
        wrong += [(tmp_path / f"{name}.rel", out, *USUAL), (tmp_path / f"{name}.rel", out, *bad_place)]
    for arguments in wrong:
        code, said = command(*arguments)
        assert code == 5 and said.count("\n") == 1 and len(said) > 10 and not out.exists(), (arguments, code, said)


@of_the_network
def test_the_file_fits_where_the_document_says_to_load_it(made, machine):
    """No higher than so that it ends before the BASIC ROM or the I/O; and it is placed from there."""
    files, routine = made
    document = (ROOT / "docs/INTEGRATION.md").read_text()
    rule, = [line for line in document.splitlines() if line.startswith("1. Bring `caissa.rel` into memory")]
    for end, when in (0xA000, "while BASIC is switched in"), (0xD000, "while only BASIC is out"):
        without, with_it = (min(end - len(files[book, size]) & 0xFF00 for size in (4, 2, 0)) for book in (0, 1))
        assert f"no higher than `${without:04X}`, with the book `${with_it:04X}`, {when}" in rule
    for (book, size), end in itertools.product(VARIANTS, (0xA000, 0xD000)):
        file = files[book, size]
        highest = end - len(file) & 0xFF00
        base = max(at for at in bases((book, size)) if at + place.length_of(file) <= end)
        where = base, 0x1000, 0x2000, 0x02
        status, image, _ = machine.place(routine, 0x0301, file, highest, *where)
        assert base > highest and (status, image) == python(file, *where) and not status
    # Its example.
    where = 0x3800, 0x2800, 0xC000, 0x02
    assert "`$2800` to `$9EE1`" in rule and 0x2800 + len(files[1, 4]) - 1 == 0x9EE1
    assert machine.place(routine, 0x0301, files[1, 4], 0x2800, *where)[:2] == python(files[1, 4], *where)


def test_the_maps_of_the_document(made):
    """They are possible, lie where the processor sees RAM, and leave free what they say."""
    files, _ = made
    document = (ROOT / "docs/INTEGRATION.md").read_text()
    maps = re.findall(r"^\|(.+)\| `\$(3[567])` \| `\$(\w+)` \| `\$(\w+)` \| `\$(\w+)` \| (.+) \|$", document, re.M)
    assert len(maps) == 4
    seen = {"37": {*range(0x02, 0xA0), *range(0xC0, 0xD0)}, "36": set(range(0x02, 0xD0)), "35": places.OPEN}
    for name, port, *where, yours in maps:
        variant = int("book" in name), 4
        where = [int(at, 16) for at in where]
        assert not python(files[variant], *where, 0x02)[0], name
        taken = set.union(*(places.pages(at >> 8, count) for at, count in zip(where, places.sizes(variant))))
        assert taken <= seen[port], name
        for first, last in re.findall(r"`\$(\w+)`-`\$(\w+)`", yours):
            assert not taken & set(range(int(first, 16) >> 8, (int(last, 16) >> 8) + 1)), name


# ---- the maker of the table ----

def links(changes=()):
    """Six images of 700 bytes as the linker might make them, each with a byte for every address; changes are
    (link, place, value)."""
    at = ((0x20, 0x80, 0x90, 0x02), (0x13, 0x80, 0x90, 0x02), (0x20, 0x0A, 0x90, 0x02), (0x20, 0x80, 0x0B, 0x02),
          (0x20, 0x80, 0x90, 0x6D), (0x37, 0x15, 0xC0, 0xA7))
    images = []
    for where in at:
        image = bytearray(700)
        for i, address in enumerate(where):
            for place_ in (1 + i, 255 + i, 509 + i, 690 + i):       # 254 on is the last that one byte of a list says
                image[place_] = address + 7 & 0xFF
        images.append(image)
    for number, place_, value in changes:
        images[number][place_] = value
    return [(where, bytes(image)) for where, image in zip(at, images)]


def test_the_table_is_what_changes():
    table = relocatable.table(links())
    assert table[:6] == bytes([0x20, 1, 254, 254, 181, 0])
    far = links([(number, 1, 0) for number in range(6)])        # the first of BASE is at 255 now
    assert relocatable.table(far)[:6] == bytes([0x20, 255, 1, 254, 181, 0])


@pytest.mark.parametrize("changes, said", [
    ([(1, 300, 9)], "byte $012c is explained by no rule: BASE"),
    ([(4, 1, 0x27 + 0x6B)], "byte $0001 is explained by two rules: BASE and ZP"),
    ([(5, 300, 9)], "is not the image with all addresses changed: byte $012c")])
def test_a_byte_that_no_rule_or_two_explain_ends_the_build(changes, said):
    with pytest.raises(SystemExit, match=said.replace("$", r"\$")):
        relocatable.table(links(changes))


# ---- the engine there ----

# BOOK and TT_KB, then BASE, WORK, TT and ZP. The first is the plan of BOS64; the next two need BASIC's ROM out, and
# what lies from $E000 on the KERNAL's too.
PLACES = [((1, 4), 0x1000, 0x7800, 0x8800, 0x02), ((0, 4), 0x7000, 0xE000, 0x6000, 0x02),
          ((0, 4), 0x5800, 0xC000, 0xEF00, 0xA7), ((1, 4), 0x0A00, 0xBF00, 0xA000, 0x5B),
          ((0, 4), 0x4000, 0xB000, 0x3000, 0x37)]


def test_it_plays_the_same_and_as_fast(made, tmp_path):
    """The placed image, with the symbols of the linked one: moves, scores, nodes, depths and cycles are those of the
    usual place, and the moves and nodes those of the model. Then all that core_sim checks of the interface, with stop
    from an interrupt at any moment, and an interrupt every 1,000 cycles that changes nothing."""
    # At a position of another game core_sim begins Classic anew and the model does not, so there each has its "new".
    each = ["new"] if EVAL == "classic" else []
    lines = ["new"] + [line for position in POSITIONS[:180:15] for line in (*each, f"position {position}", "go nodes 300")]
    usual = {}
    for book in (0, 1):                 # an image with the book looks at FLAGS before each search: 12 cycles more
        assert places.link(tmp_path / f"usual{book}", (book, 4), 0x2000, 0x8800, 0xC000, 0x02)
        usual[book, 4] = ask([BUILD / "core_sim", tmp_path / f"usual{book}/core"], lines)
        assert [answer.split(" cycles")[0] for answer in usual[book, 4]] == ask([MODEL], lines)

    def run(job):
        n, (variant, *where) = job
        assert places.link(tmp_path / str(n), variant, *where)
        core = tmp_path / str(n) / "core"
        core.with_suffix(".bin").write_bytes(python(made[0][variant], *where)[1])
        assert ask([BUILD / "core_sim", core], lines) == usual[variant]
        assert ask([BUILD / "core_sim", core], lines, 1000) == usual[variant]
        host = subprocess.run([BUILD / "core_sim", core, "--host"], env={**os.environ, "TICK": "1000"},
                              capture_output=True, text=True)
        assert host.returncode == 0, host.stderr
        assert host.stdout.count("stops") == 2 and "cancelled 200 " in host.stdout
    with ThreadPoolExecutor() as pool:
        list(pool.map(run, enumerate(PLACES)))


def test_a_read_outside_its_memory_is_noticed_there_too(made, tmp_path):
    """As test_a_read_of_rom_is_noticed, for an image with working memory from $E000 on: $B2A9 belongs to the image, and
    $DFA9 to nobody."""
    assert places.link(tmp_path / "link", *PLACES[1])
    core = tmp_path / "link/core"
    names, image = symbols(core), bytearray(core.with_suffix(".bin").read_bytes())
    at = names["no_take_back"] - 2 - names["image_start"]
    for high, noticed in ((0xB2, False), (0xDF, True)):
        shutil.copy2(core.with_suffix(".sym"), tmp_path / "changed.sym")
        (tmp_path / "changed.bin").write_bytes(image[:at] + bytes([high]) + image[at + 1:])
        done = subprocess.run([BUILD / "core_sim", tmp_path / "changed"], input="new\nposition startpos moves e2e4\ngo nodes 5\n",
                              capture_output=True, text=True)
        assert (done.returncode != 0) == noticed and ("a read of dfa9 from " in done.stderr) == noticed, done.stderr
