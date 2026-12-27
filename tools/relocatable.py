#!/usr/bin/env python3
"""The file that tools/place.py and tools/place.s place: an image and which of its bytes change with its addresses.

    python3 tools/relocatable.py OUT LINK LINK LINK LINK LINK LINK      as `make relocatable` calls it

Each LINK is an image and its symbols, without .bin and .sym: the one that goes into the file; the same with another
BASE, another WORK, another TT, another ZP; and with all four changed. So nobody keeps the table by hand: a byte that
differs in the second image has to do so by as much as BASE does, and may not differ in the next three. If it is
otherwise, or the table does not make the last image out of the first, the build ends here. place.py has the format.

A byte that is the same in all six images and another at some other place, as of (WORK >= $C000), is not seen here, and
no number of samples would change that for every rule there can be. The guard against it are the comparisons with the
linker: a sample in tests/test_place.py, every BASE and every ZP in tests/places.py."""
import sys
from pathlib import Path

import place

NAMES = "BASE", "WORK", "TT", "ZP"


def read(link):
    """The high bytes of the three addresses and ZP, and the image."""
    symbols = {name: int(value, 16) for value, _, name in
               (line.split() for line in Path(f"{link}.sym").read_text().splitlines())}
    if symbols["zp_end"] - symbols["ZP"] != place.ZERO_PAGE:
        sys.exit(f"the engine uses {symbols['zp_end'] - symbols['ZP']} bytes of zero page: change place.py and place.s")
    return tuple(symbols[name] >> 8 * (name != "ZP") for name in NAMES), Path(f"{link}.bin").read_bytes()


def table(links):
    (first, image), *moved, (places, last) = links
    lists, rule = [], {}
    for n, (where, changed) in enumerate(moved):
        assert [i for i in range(4) if where[i] != first[i]] == [n] and len(changed) == len(image)
        for at in (i for i, (a, b) in enumerate(zip(image, changed)) if a != b):
            if (changed[at] - image[at] - where[n] + first[n]) & 0xFF:
                sys.exit(f"byte ${at:04x} is explained by no rule: {NAMES[n]} changes by {where[n] - first[n]} pages or "
                         f"bytes, and it goes from {image[at]} to {changed[at]}")
            if at in rule:
                sys.exit(f"byte ${at:04x} is explained by two rules: {rule[at]} and {NAMES[n]}")
            rule[at] = NAMES[n]
        done, steps = 0, bytearray([first[n]])
        for at in (i for i in range(len(image)) if rule.get(i) == NAMES[n]):
            while at - done > 254:
                steps.append(255)
                done += 254
            steps.append(at - done)
            done = at
        lists.append(steps + b"\0")
    made = bytearray(image)
    for at, name in rule.items():
        n = NAMES.index(name)
        made[at] = made[at] + places[n] - first[n] & 0xFF
    wrong = [i for i, (a, b) in enumerate(zip(made, last)) if a != b]
    if wrong or len(made) != len(last):
        sys.exit(f"what the table makes is not the image with all addresses changed: byte ${(wrong + [len(made)])[0]:04x}")
    return b"".join(lists)


def main():
    links = [read(link) for link in sys.argv[2:]]
    file = links[0][1] + table(links)
    where, last = links[-1]
    assert place.place(file, *(page << 8 for page in where[:3]), where[3]) == last
    Path(sys.argv[1]).write_bytes(file)


if __name__ == "__main__":
    main()
