#!/usr/bin/env python3
"""The include files for ACME, KickAssembler and ca65, out of the header for C.

    python3 tools/headers.py src/include/caissa_core.h DIRECTORY       as `make headers` calls it

writes caissa.a, caissa.asm and caissa.inc. In each of them the constants have the names of the header, the entries and
the fields of the parameter block are addresses in small letters: caissa_go, caissa_from. CAISSA_BASE has to be defined
before the include."""
import re
import sys
from pathlib import Path

FORMATS = {"caissa.a": (";", "{} = {}", "ACME"), "caissa.asm": ("//", ".label {} = {}", "KickAssembler"),
           "caissa.inc": (";", "{} = {}", "ca65")}
NUMBER = r"(0x[0-9A-Fa-f]+|\d+)"


def names(header):
    """(name, value, is it an address from CAISSA_BASE on?), in the order of the header."""
    entries = False
    for line in header.splitlines():
        if line.startswith("/*"):
            entries = line.startswith(("/* Entries", "/* Places"))
        if found := re.match(rf"#define (CAISSA_\w+) +{NUMBER}\b", line) or re.match(rf"    (CAISSA_\w+) = {NUMBER}\b", line):
            name, value = found[1], int(found[2], 0)
            if name != "CAISSA_BASE":
                yield (name.lower() if entries else name), value, entries
        elif found := re.match(rf"CAISSA_AT\((\w+), {NUMBER}\);", line):
            yield f"caissa_{found[1]}", 0x40 + int(found[2]), True


def main():
    source, directory = map(Path, sys.argv[1:])
    said = list(names(source.read_text()))
    assert len({name for name, *_ in said}) == len(said) > 90
    for file, (remark, form, assembler) in FORMATS.items():
        lines = [f"{remark} Caissa for {assembler}: made from {source.name} by tools/headers.py. Define CAISSA_BASE before."]
        for name, value, address in said:
            lines.append(form.format(name, f"CAISSA_BASE + ${value:04x}" if address else f"${value:02x}"))
        (directory / file).write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
