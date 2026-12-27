#!/usr/bin/env python3
"""The archives of a release, out of what is built.

    python3 tools/release.py IMAGE IMAGE_WITH_BOOK OUT        as `make release` calls it

writes OUT/caissa-VERSION.tar.gz and .zip. Nothing in them says when, where or by whom they were made: the files are
sorted and have one time, one mode and no owner."""
import gzip
import hashlib
import io
import re
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def disk(title, programs):
    """A .d64 with the programs, (name, bytes) each, the bytes with their address first: the 35 tracks of a 1541."""
    sizes = {track: 21 - 2 * (track > 17) - (track > 24) - (track > 30) for track in range(1, 36)}
    sectors = {(track, sector): bytes(256) for track in sizes for sector in range(sizes[track])}
    # As the drive does: outwards from track 18, which is the directory's, every tenth sector for its speed.
    order = []
    for track in [*range(17, 0, -1), *range(19, 36)]:
        left, sector = list(range(sizes[track])), 0
        while left:
            sector = next((s for s in left if s >= sector), left[0])
            left.remove(sector)
            order.append((track, sector))
            sector = (sector + 10) % sizes[track]
    entries, used = b"", {(18, 0), (18, 1)}
    if len(programs) > 8:
        sys.exit("the directory of the disk has one sector, for 8 programs")
    for name, data in programs:
        parts = [data[at:at + 254] for at in range(0, len(data), 254)]
        if len(parts) > len(order):
            sys.exit(f"no room on the disk for {name}")
        chain, order = order[:len(parts)], order[len(parts):]
        for part, here, following in zip(parts, chain, [*chain[1:], (0, len(parts[-1]) + 1)]):
            sectors[here] = (bytes(following) + part).ljust(256, b"\0")
        used.update(chain)
        entries += (bytes([0, 0, 0x82, *chain[0]]) + name.upper().encode().ljust(16, b"\xA0")).ljust(30, b"\0") \
            + len(parts).to_bytes(2, "little")
    free = b""
    for track in sizes:
        bits = sum(1 << sector for sector in range(sizes[track]) if (track, sector) not in used)
        free += bytes([bits.bit_count()]) + bits.to_bytes(3, "little")
    sectors[18, 0] = (bytes([18, 1, 0x41, 0]) + free + title.upper().encode().ljust(18, b"\xA0") + b"64\xA02A"
                      + 4 * b"\xA0").ljust(256, b"\0")
    sectors[18, 1] = (b"\0\xFF" + entries[2:]).ljust(256, b"\0")
    return b"".join(sectors.values())


def main():
    image, with_book, out = map(Path, sys.argv[1:])
    version = (ROOT / "VERSION").read_text().strip()
    header = (ROOT / "src/include/caissa_core.h").read_text()
    if (said := ".".join(re.findall(r"#define CAISSA_VERSION_(?:MAJOR|MINOR|PATCH) (\d+)", header))) != version:
        sys.exit(f"VERSION is {version}, and src/include/caissa_core.h says {said}")
    # Where they are in the repository after a build, so that a text or a command that names them is right in both.
    sources = {str(path.relative_to(ROOT)): path for path in (
        *(ROOT / name for name in ("README.md", "LICENSE", "CHANGELOG.md", "VERSION", "tools/place.py", "src/include/caissa_core.h",
                                   "examples/chess/chess.c", "platforms/plus4/game.a", "build/plus4/chess.prg")),
        *(ROOT / "examples").glob("*.*"),
        *(path for kind in ("md", "png", "svg") for path in (ROOT / "docs").glob(f"*.{kind}")))}
    built = "core.bin", "core.sym", "core.prg", "caissa.rel"
    sources |= {f"build/6502/{name}": image / name
                for name in (*built, "place.bin", "chess.prg", "caissa.a", "caissa.asm", "caissa.inc")}
    sources |= {f"build/6502-with-book/{name}": with_book / name for name in built}
    files = {name: path.read_bytes() for name, path in sources.items()}

    usual, book = "build/6502/", "build/6502-with-book/"
    files["caissa.d64"] = disk(f"caissa {version}", [
        ("chess", files[usual + "chess.prg"]), ("core", files[usual + "core.prg"]), ("core book", files[book + "core.prg"]),
        ("caissa.rel", b"\0\x20" + files[usual + "caissa.rel"]), ("caissa.rel book", b"\0\x20" + files[book + "caissa.rel"]),
        ("place", b"\0\xC0" + files[usual + "place.bin"])])
    files["caissa-plus4.d64"] = disk(f"caissa {version}", [("chess", files["build/plus4/chess.prg"])])
    files["SHA256SUMS"] = "".join(f"{hashlib.sha256(files[name]).hexdigest()}  {name}\n" for name in sorted(files)).encode()

    out.mkdir(parents=True, exist_ok=True)
    tar, squeezed, packed = io.BytesIO(), io.BytesIO(), io.BytesIO()
    with tarfile.open(fileobj=tar, mode="w", format=tarfile.USTAR_FORMAT) as archive, \
            zipfile.ZipFile(packed, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zipped:
        for name in sorted(files):
            entry = tarfile.TarInfo(f"caissa-{version}/{name}")         # time and owner are 0, the mode is 0644
            entry.size = len(files[name])
            archive.addfile(entry, io.BytesIO(files[name]))
            entry = zipfile.ZipInfo(f"caissa-{version}/{name}")         # 1 January 1980, the first there is
            entry.create_system, entry.external_attr = 3, 0o100644 << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            zipped.writestr(entry, files[name])
    # Not gzip.compress, whose header is another in Python 3.12.
    with gzip.GzipFile("", "wb", 9, squeezed, mtime=0) as stream:
        stream.write(tar.getvalue())
    for kind, data in (".tar.gz", squeezed.getvalue()), (".zip", packed.getvalue()):
        path = out / f"caissa-{version}{kind}"
        path.write_bytes(data)
        print(f"{hashlib.sha256(data).hexdigest()}  {path}  {len(data)} bytes")


if __name__ == "__main__":
    main()
