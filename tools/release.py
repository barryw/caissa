#!/usr/bin/env python3
"""The archives of a release, out of what is built.

    python3 tools/release.py IMAGE IMAGE_WITH_BOOK OUT C1541        as `make release` calls it

writes OUT/caissa-VERSION.tar.gz and .zip. Nothing in them says when, where or by whom they were made: the files are
sorted and have one time, one mode and no owner. Without C1541 there is no caissa.d64 in them, and that is said."""
import gzip
import hashlib
import io
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def disk(c1541, version, programs):
    """A .d64 with the programs, (name, address, bytes) each, as the KERNAL loads them: the address first."""
    with tempfile.TemporaryDirectory() as folder:
        command = [c1541, "-format", f"caissa {version},64", "d64", "caissa.d64"]
        for n, (name, address, data) in enumerate(programs):
            Path(folder, f"{n}.prg").write_bytes(address.to_bytes(2, "little") + data)
            command += ["-write", f"{n}.prg", name]
        done = subprocess.run(command, cwd=folder, capture_output=True, text=True)
        made = Path(folder, "caissa.d64")
        if done.returncode or not made.exists():
            sys.exit(f"{c1541} made no disk:\n{done.stdout}{done.stderr}")
        return made.read_bytes()


def main():
    image, with_book, out = map(Path, sys.argv[1:4])
    version = (ROOT / "VERSION").read_text().strip()
    sources = {name: ROOT / name for name in ("LICENSE", "CHANGELOG.md", "VERSION", "docs/EMBEDDING.md", "docs/RESULTS.md")}
    sources |= {"place.py": ROOT / "tools/place.py", "place.bin": image / "place.bin", "chess.prg": image / "chess.prg",
                "include/caissa_core.h": ROOT / "src/include/caissa_core.h"}
    sources |= {f"include/caissa.{kind}": image / f"caissa.{kind}" for kind in ("a", "asm", "inc")}
    for folder, build in ("engine", image), ("engine-with-book", with_book):
        sources |= {f"{folder}/{name}": build / name for name in ("core.bin", "core.sym", "caissa.rel")}
    files = {name: path.read_bytes() for name, path in sources.items()}

    if c1541 := shutil.which(sys.argv[4]):
        game = files["chess.prg"]
        files["caissa.d64"] = disk(c1541, version, [
            ("chess", int.from_bytes(game[:2], "little"), game[2:]),
            ("core", 0x2000, files["engine/core.bin"]), ("core book", 0x2000, files["engine-with-book/core.bin"]),
            ("caissa.rel", 0x2000, files["engine/caissa.rel"]),
            ("caissa.rel book", 0x2000, files["engine-with-book/caissa.rel"]), ("place", 0xC000, files["place.bin"])])
    else:
        print(f"no caissa.d64 in the archives: {sys.argv[4]} is missing, it is part of VICE")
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
