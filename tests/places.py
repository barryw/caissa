"""Caissa placed when it is loaded, by tools/place.py and by the routine of tools/place.s, against images linked for the
same addresses.

    python3 tests/places.py     every page where the image can begin, with working memory and table in three ways, and
                                every ZP, with and without the book and with each size of the table; make test-place

It ends with an error at the first difference. test_place.py takes a sample of the same. WORKERS is how many work at
once."""
import ctypes
import itertools
import os
import random
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from test_nmos6502 import SIMULATOR, SOURCES, Cpu
from test_shadow import BUILD, ROOT, make

sys.path.insert(0, str(ROOT / "tools"))
import place  # noqa: E402

WORKERS = int(os.environ.get("WORKERS", 8))
VARIANTS = [(book, size) for book in (0, 1) for size in (4, 2, 0)]     # BOOK, TT_KB
ZERO_PAGE = 89
# What a host may give, whatever ROM it has to switch out for it: said here once more, page by page.
OPEN = {*range(0x02, 0xD0), *range(0xE0, 0xFF)}


def pages(at, count):
    return set(range(at, at + count))


def sizes(variant):
    """Pages of the image, WORK and TT."""
    return 0x68 if variant[0] else 0x60, 16, 4 * variant[1]


def right(variant, base, work, table, zp):
    """What a placer has to say, by the first reason in its order, for addresses of 2 bytes."""
    if (base | work | table) & 0xFF:
        return 1
    if not 2 <= zp <= 0x100 - ZERO_PAGE:
        return 2
    taken = [pages(at >> 8, count) for at, count in zip((base, work, table), sizes(variant))]
    if not set.union(*taken) <= OPEN:
        return 3
    return 4 if any(a & b for a, b in itertools.combinations(taken, 2)) else 0


def bases(variant):
    return [page << 8 for page in range(256) if pages(page, sizes(variant)[0]) <= OPEN]


def ways(variant, base):
    """WORK and TT as low as they go, as high as they go, and anywhere."""
    chance = random.Random(f"{variant} {base}")
    every = [page << 8 for page in range(256)]
    mixed = chance.sample(every, 256), chance.sample(every, 256)
    for works, tables in ((every, every), (every[::-1], every[::-1]), mixed):
        yield next((w, t) for w in works for t in tables if not right(variant, base, w, t, 2))


def link(where, variant, base, work, table, zp):
    """The linker's image for these addresses, or None if it refuses."""
    where.mkdir()
    for name in ("gen_tables", "tables.s", "constants.inc"):
        shutil.copy2(BUILD / name, where)
    made = make("image", f"IMAGE={where}", "ROMS=0", f"BASE={base:#x}", f"WORK={work:#x}", f"TT={table:#x}",
                f"ZP={zp:#x}", f"BOOK={variant[0]}", f"TT_KB={variant[1]}")
    if made.returncode:
        assert "error: " in made.stderr, made.stderr       # of the assembler or the linker
        return None
    return (where / "core.bin").read_bytes()


def python(file, *where):
    """What tools/place.py makes of it: a status and an image."""
    try:
        return 0, place.place(file, *where)
    except place.Refused as refused:
        return refused.status, None


# To the host's $0300. Returns the lowest stack pointer, or -1 if the routine leaves itself or does not end.
RUN = """
#include "nmos6502.h"
int run(cpu6502_t *c, int start, int end)
{
    int lowest = c->sp;

    while (c->pc != 0x0300) {
        if (c->pc < start || c->pc >= end || c->cycles > 3000000) return -1;
        nmos6502_step(c);
        if (c->sp < lowest) lowest = c->sp;
    }
    return lowest;
}
"""


class Machine:
    """A 6502 with 64 KB of the host's bytes, in which the routine of tools/place.s runs."""

    def __init__(self, directory):
        source, library = Path(directory) / "run.c", Path(directory) / "run.so"
        source.write_text(RUN)
        subprocess.run(["cc", "-O2", "-shared", "-fPIC", "-I", SIMULATOR, source, *SOURCES, "-o", library], check=True)
        self.run = ctypes.CDLL(str(library)).run
        self.host = random.Random(1).randbytes(65536)

    def place(self, routine, at, file, source, base, work, table, zp, block=0x60):
        """Status, image and cycles, from the JSR on. Whatever else has changed is an error."""
        cpu = Cpu(pc=at, sp=0xF0, status=0x2D, x=block)        # D and I are set
        memory = bytearray(self.host)
        memory[0x1F1:0x1F3] = b"\xFF\x02"                       # it returns to $0300
        for address, data in ((source, file), (at, routine)):
            memory[address:address + len(data)] = data
        given = b"".join(n.to_bytes(2, "little") for n in (source, base, work, table)) + bytes([zp])
        memory[block:block + 9] = given
        ctypes.memmove(cpu.mem, bytes(memory), 65536)
        lowest = self.run(ctypes.byref(cpu), at, at + len(routine))
        assert lowest >= 0, f"at {cpu.pc:04x} after {cpu.cycles} cycles"
        assert (cpu.sp, cpu.status & 0x0C) == (0xF2, 0x04) and lowest >= 0xF2 - 6
        after = bytes(cpu.mem)
        length = place.length_of(file) if not cpu.a else 0
        image = after[base:base + length]
        its_own = [(block, 16), (0x101 + lowest, 0xF0 - lowest), (base, length), (source, len(file) if length else 0)]
        for start, count in its_own:
            memory[start:start + count] = after[start:start + count]
        assert after == memory, [hex(n) for n in range(65536) if after[n] != memory[n]][:9]
        return cpu.a, image, cpu.cycles + 6


def sources(file, base):
    """Where a host may have loaded it: in its place, a little below and above, so that the two overlap, and at both ends.
    There has to be room for the file, and for the routine at $0300 and the zero page."""
    length = len(file)
    return [at for at in (base, base - 0x123, base + 0x45, 0x0801, 0xFFF0 - length)
            if at >= 0x0600 and at + length <= 0x10000]


def files(directory):
    """What make relocatable makes, by variant, and the routine."""
    def build(variant):
        where = Path(directory) / f"file{variant[0]}{variant[1]}"
        where.mkdir()
        made = make("relocatable", f"IMAGE={where}", f"BOOK={variant[0]}", f"TT_KB={variant[1]}")
        assert made.returncode == 0, made.stdout + made.stderr
        return (where / "caissa.rel").read_bytes(), (where / "place.bin").read_bytes()
    with ThreadPoolExecutor(WORKERS) as pool:
        built = dict(zip(VARIANTS, pool.map(build, VARIANTS)))
    return {variant: file for variant, (file, _) in built.items()}, built[VARIANTS[0]][1]


def every_place():
    for variant in VARIANTS:
        for base in bases(variant):
            for work, table in ways(variant, base):
                yield variant, base, work, table, 0x02
        for zp in range(2, 0x101 - ZERO_PAGE):
            yield variant, 0x2000, 0x8800, 0xC000, zp


def compare(directory, placed, jobs):
    """Each place: the linked image is that of place.py."""
    def one(job):
        n, (variant, *where) = job
        folder = Path(directory) / f"link{n}"
        linked = link(folder, variant, *where)
        shutil.rmtree(folder)
        assert linked and python(placed[variant], *where) == (0, linked), (variant, *map(hex, where))
    with ThreadPoolExecutor(WORKERS) as pool:
        return len(list(pool.map(one, enumerate(jobs))))


def odd_places(count, seed):
    """Half of them anywhere, mostly wrong; half of them right, or one page away from it."""
    chance = random.Random(seed)
    edges = (0x00, 0x01, 0x02, 0x10, 0x20, 0x68, 0x70, 0x71, 0x78, 0x79, 0x80, 0xB8, 0xC0, 0xC1, 0xC8, 0xD0, 0xDF, 0xE0,
             0xEF, 0xF0, 0xF7, 0xF8, 0xFF)
    known = {}
    for n in range(count):
        variant = chance.choice(VARIANTS)
        if n % 2:
            where = [(chance.choice(edges) if chance.random() < .6 else chance.randrange(256)) << 8 for _ in range(3)]
        else:
            base = chance.choice(bases(variant))
            known[variant, base] = known.get((variant, base)) or list(ways(variant, base))
            where = [base, *chance.choice(known[variant, base])]
            where[chance.randrange(3)] += chance.choice((-0x100, 0, 0x100))
            where = [at & 0xFFFF for at in where]
        yield variant, *where, chance.choice((0x60, 0xA7, 0xA8, 0x01, 0x00, 0xFF)) if chance.random() < .2 else 0x02


def main():
    with tempfile.TemporaryDirectory() as directory, ThreadPoolExecutor(WORKERS) as pool:
        made = make("image")
        assert made.returncode == 0, made.stdout + made.stderr
        placed, routine = files(directory)
        jobs = list(every_place())
        count = compare(directory, placed, jobs)
        print(f"place.py and the linker: {count} places, no difference", flush=True)

        machine = Machine(directory)

        def run(job):
            n, (variant, base, *rest) = job
            some = sources(placed[variant], base)
            source = some[n % len(some)]
            # The routine lies where neither the file nor the image is.
            at = next(a for a in (0x0301, 0x7F01, 0xF123, 0xC0DE, 0x0401, 0xFD00) if all(
                a + len(routine) <= start or a >= start + size
                for start, size in ((source, len(placed[variant])), (base, place.length_of(placed[variant])))))
            status, image, cycles = machine.place(routine, at, placed[variant], source, base, *rest)
            assert (status, image) == python(placed[variant], base, *rest), (variant, hex(source), hex(base))
            return cycles
        cycles = list(pool.map(run, enumerate(jobs)))
        print(f"place.s and place.py: {len(cycles)} places, no difference; {min(cycles)} to {max(cycles)} cycles", flush=True)

        def refuse(job):
            variant, *where = job
            status = right(variant, *where)
            assert python(placed[variant], *where)[0] == status, (variant, *map(hex, where))
            if status:
                assert machine.place(routine, 0x0301, placed[variant], 0x0801, *where)[0] == status
            return status
        odd = list(odd_places(20000, 1))
        said = list(pool.map(refuse, odd))
        print(f"refused or not, both placers: {len(odd)} places, by status {[said.count(n) for n in range(5)]}", flush=True)

        def linker(job):
            n, (variant, *where) = job
            assert (link(Path(directory) / f"odd{n}", variant, *where) is None) == bool(right(variant, *where)), where
        some = odd[:600]
        list(pool.map(linker, enumerate(some)))
        print(f"refused or not, the linker with ROMS=0: {len(some)} of these", flush=True)


if __name__ == "__main__":
    main()
