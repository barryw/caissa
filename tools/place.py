#!/usr/bin/env python3
"""Makes the image of Caissa for the addresses that a host wants, from the file of `make relocatable`.

    python3 tools/place.py build/6502/caissa.rel OUT BASE WORK TT ZP

    python3 tools/place.py build/6502/caissa.rel engine.bin 0x1000 0x7000 0x8000 0x02

OUT is what `make image` with these addresses makes, byte for byte. Nothing but Python is needed. tools/place.s does the
same in the C64, with the same rules and the same status, which is the exit code here; 5 is a wrong file or command.
docs/EMBEDDING.md explains both.

The file is the image, whose header says how long it is, and four lists of the bytes that change: with BASE, WORK, TT and
ZP. A list begins with what the image in the file is linked for: the high byte of the address, or ZP. Then each byte says
how much further on the next one is that changes by as much as the address; 255 is a step of 254 with nothing to change
there, and 0 the end."""
import sys

ZERO_PAGE = 89          # bytes that the engine uses, from ZP on
WORK_PAGES = 16
REASONS = {1: "BASE, WORK and TT must begin a page",
           2: f"ZP must be $02 or later, with {ZERO_PAGE} bytes from there to $FF",
           3: "image, WORK and TT must not touch page 0 or 1, $D000-$DFFF or $FF00-$FFFF",
           4: "image, WORK and TT overlap"}


class Refused(ValueError):
    def __init__(self, status):
        super().__init__(REASONS[status])
        self.status = status


def length_of(file):
    """That of the image, from its header."""
    return int.from_bytes(file[0x2D:0x2F], "little")


def check(image_pages, table_pages, base, work, table, zp):
    if any(at & 0xFF for at in (base, work, table)):
        raise Refused(1)
    if not 2 <= zp <= 0x100 - ZERO_PAGE:
        raise Refused(2)
    regions = [(base >> 8, (base >> 8) + image_pages), (work >> 8, (work >> 8) + WORK_PAGES)]
    if table_pages:
        regions.append((table >> 8, (table >> 8) + table_pages))
    if not all(2 <= start and end <= 0xD0 or 0xE0 <= start and end <= 0xFF for start, end in regions):
        raise Refused(3)
    regions.sort()
    if any(end > start for (_, end), (start, _) in zip(regions, regions[1:])):
        raise Refused(4)


def place(file, base, work, table, zp):
    """The image for these addresses. Raises Refused."""
    length = length_of(file)
    check((length + 255) // 256, file[0x2B], base, work, table, zp)     # the size of the table in KB, times 4
    image, rest = bytearray(file[:length]), iter(file[length:])
    for value in (base >> 8, work >> 8, table >> 8, zp):
        change, at = value - next(rest), 0
        while distance := next(rest):
            at += min(distance, 254)
            if distance < 255:
                image[at] = image[at] + change & 0xFF
    return bytes(image)


def end(status, text):
    print(text, file=sys.stderr)
    sys.exit(status)


def main():
    if len(sys.argv) != 7:
        end(5, __doc__)
    source, out, *where = sys.argv[1:]
    with open(source, "rb") as f:
        file = f.read()
    if file[0x20:0x27] != b"CAISSA\1" or len(file) <= length_of(file):
        end(5, f"{source} is not a file of make relocatable")
    try:
        image = place(file, *(int(n, 0) for n in where))
    except Refused as refused:
        end(refused.status, refused)
    with open(out, "wb") as f:
        f.write(image)


if __name__ == "__main__":
    main()
