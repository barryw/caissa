"""The release archive: what is in it, that it is the same wherever it is made, and that it is enough to use the engine."""
import ctypes
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile

import pytest

from test_shadow import BUILD, ROOT

sys.path.insert(0, str(ROOT / "tools"))
import release as release_tool  # noqa: E402

VERSION = (ROOT / "VERSION").read_text().strip()
ARCHIVES = [f"caissa-{VERSION}{kind}" for kind in (".tar.gz", ".zip")]
USUAL, BOOK = "build/6502/", "build/6502-with-book/"
CONTENT = {
    "README.md", "CHANGELOG.md", "LICENSE", "SHA256SUMS", "VERSION", "caissa.d64", "caissa-plus4.d64",
    "platforms/plus4/game.a", "build/plus4/chess.prg", "tools/place.py", "src/include/caissa_core.h",
    "examples/chess/chess.c", "examples/example.bas", "examples/example.c", "examples/first.a", "examples/first.asm",
    "examples/first.c", "examples/first.s", "examples/game.a", "examples/placed.a",
    *(USUAL + name for name in ("place.bin", "chess.prg", "caissa.a", "caissa.asm", "caissa.inc")),
    *(place + name for place in (USUAL, BOOK) for name in ("core.bin", "core.sym", "core.prg", "caissa.rel")),
    *(f"docs/{path.name}" for path in (ROOT / "docs").iterdir() if path.suffix in (".md", ".png", ".svg"))}
# Names of machines, by the first half of their SHA-256, so that they are not named here.
PRIVATE = {"1bf417bd87162d5d77a5ce3259e81bde", "454bedc703c397ac8232242a50aa3d5f",
           "9535deb12f7d4b83a1fc6d16b33b1639"}


def make(tree, *arguments):
    return subprocess.run(["make", "-s", "-C", tree, *arguments], capture_output=True, text=True)


def private(data):
    """Home paths and names of machines."""
    found = re.findall(rb"/Users/|/home/|/private/|/root/", data)
    if b"\0" not in data:
        found += [word for word in set(re.findall(rb"[a-z0-9]+", data.lower()))
                  if hashlib.sha256(word).hexdigest()[:32] in PRIVATE]
    return found


def release(tree):
    """`make release`, in a copy, for the archives in build/ may be those of the user."""
    for folder in ("src", "examples", "platforms", "model", "tools", "docs"):
        shutil.copytree(ROOT / folder, tree / folder, ignore=shutil.ignore_patterns("__pycache__"))
    for name in ("Makefile", "README.md", "VERSION", "LICENSE", "CHANGELOG.md"):
        shutil.copy(ROOT / name, tree)          # with a new time
    made = make(tree, "release")
    assert made.returncode == 0, made.stdout + made.stderr


@pytest.fixture(scope="module")
def released(tmp_path_factory):
    """The archive, and unpacked too."""
    if not shutil.which("acme"):
        pytest.skip("acme is not here")
    made = make(ROOT, "build/6502/chess.prg")
    if "is part of the llvm-mos SDK" in made.stderr:
        pytest.skip(made.stderr.strip())
    assert made.returncode == 0, made.stdout + made.stderr
    tree = tmp_path_factory.mktemp("release") / "a tree"
    release(tree)
    with tarfile.open(tree / "build/release" / ARCHIVES[0]) as archive:
        archive.extractall(tree / "unpacked", filter="data")
    return tree


def test_the_archive_has_what_it_should_and_the_sums_are_right(released):
    root = released / "unpacked" / f"caissa-{VERSION}"
    files = {str(p.relative_to(root)): p.read_bytes() for p in root.rglob("*") if p.is_file()}
    assert files.keys() == CONTENT
    sums = dict(reversed(line.split("  ")) for line in files.pop("SHA256SUMS").decode().splitlines())
    assert sums == {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}
    with zipfile.ZipFile(released / "build/release" / ARCHIVES[1]) as archive:
        assert {name.partition("/")[2] for name in archive.namelist()} == CONTENT
        assert all(archive.read(f"caissa-{VERSION}/{name}") == data for name, data in files.items())
    for name, data in files.items():
        assert not private(data), name


def test_another_directory_and_time_give_the_same_bytes(released, tmp_path):
    release(tmp_path / "another")
    for name in ARCHIVES:
        assert (tmp_path / "another/build/release" / name).read_bytes() == (released / "build/release" / name).read_bytes(), name


def programs(disk):
    """What a drive finds: by the directory, name and bytes; and the blocks that are taken by the map."""
    sizes = [21] * 17 + [19] * 7 + [18] * 6 + [17] * 5
    assert len(disk) == 256 * sum(sizes)
    seen = {(18, 0)}

    def chain(track, sector):
        while track:
            assert sector < sizes[track - 1] and (track, sector) not in seen
            seen.add((track, sector))
            at = 256 * (sum(sizes[:track - 1]) + sector)
            track, sector = disk[at:at + 2]
            yield disk[at + 2:at + (256 if track else sector + 1)]

    found = {}
    for entries in list(chain(18, 1)):
        for entry in (entries[at:at + 30] for at in range(0, 254, 32)):
            if entry[0]:
                blocks = list(chain(*entry[1:3]))
                assert entry[0] == 0x82 and int.from_bytes(entry[28:30], "little") == len(blocks)
                found[entry[3:19].rstrip(b"\xA0").decode().lower()] = b"".join(blocks)
    for track, count in enumerate(sizes, 1):
        free, *bits = disk[256 * sum(sizes[:17]) + 4 * track:][:4]
        is_free = [bits[n // 8] >> n % 8 & 1 for n in range(24)]
        assert is_free == [n < count and (track, n) not in seen for n in range(24)] and free == sum(is_free)
    return found


def test_the_disk_has_the_game_and_the_engine(released):
    root = released / "unpacked" / f"caissa-{VERSION}"
    disk, files = root / "caissa.d64", {}
    for name, start, file in (
            ("chess", b"", "chess.prg"), ("core", b"\0\x20", "core.bin"), ("core book", b"\0\x20", BOOK + "core.bin"),
            ("caissa.rel", b"\0\x20", "caissa.rel"), ("caissa.rel book", b"\0\x20", BOOK + "caissa.rel"),
            ("place", b"\0\xC0", "place.bin")):
        files[name] = start + (root / (file if "/" in file else USUAL + file)).read_bytes()
    assert programs(disk.read_bytes()) == files
    if shutil.which("c1541"):                       # and the same by another's hand
        for name, data in files.items():
            subprocess.run(["c1541", disk, "-read", name, released / "read.prg"], capture_output=True, check=True)
            assert (released / "read.prg").read_bytes() == data


def test_the_disk_for_the_plus4_has_the_game_with_the_same_engine(released):
    root = released / "unpacked" / f"caissa-{VERSION}"
    game = (root / "build/plus4/chess.prg").read_bytes()
    assert programs((root / "caissa-plus4.d64").read_bytes()) == {"chess": game}
    assert game[:2] == b"\x01\x10" and game[2 + 0x2000 - 0x1001:] == (root / USUAL / "core.bin").read_bytes()


@pytest.mark.parametrize("length", [1, 253, 254, 255, 508])
def test_a_disk_with_a_last_block_of_any_length(length):
    data = bytes(range(1, 128)) * 4
    assert programs(release_tool.disk("title", [("a", data[:length]), ("b", b"b")])) == {"a": data[:length], "b": b"b"}


def test_what_does_not_fit_on_a_disk_is_refused():
    with pytest.raises(SystemExit, match="no room"):
        release_tool.disk("title", [("a", bytes(254 * 664)), ("b", b"b")])
    with pytest.raises(SystemExit, match="8 programs"):
        release_tool.disk("title", [(str(n), b"a") for n in range(9)])


def test_nothing_private_is_in_the_repository():
    files = [path for folder in ("src", "model", "tests", "tools", "examples") for path in (ROOT / folder).rglob("*")
             if path.is_file() and "__pycache__" not in path.parts]
    files += [path for path in (*ROOT.iterdir(), *(ROOT / "docs").iterdir()) if path.is_file() and path.name != ".git"]
    assert [str(path.relative_to(ROOT)) for path in files if private(path.read_bytes())] == ["tests/test_release.py"]


def test_a_header_of_another_version_is_not_packed(released, tmp_path):
    shutil.copytree(released / "tools", tmp_path / "tools")
    shutil.copytree(released / "src", tmp_path / "src")
    (tmp_path / "VERSION").write_text("9.8.7\n")
    done = subprocess.run([sys.executable, tmp_path / "tools/release.py", tmp_path, tmp_path, tmp_path / "out"],
                          capture_output=True, text=True)
    assert done.returncode and f"VERSION is 9.8.7, and src/include/caissa_core.h says {VERSION}" in done.stderr
    assert not (tmp_path / "out").exists()


HOST = """
        .include "caissa.i"
        .section .text
start:  ldx #2
1:      lda caissa_version,x
        sta 0x0F00,x
        dex
        bpl 1b
        jsr caissa_new_game
        lda #1
        sta caissa_depth
        jsr caissa_go
        sta 0x0F03
        sta 0x0FFF
2:      jmp 2b
"""


@pytest.mark.parametrize("folder", [USUAL, BOOK])
def test_a_host_made_from_the_archive_alone_plays(released, folder, tmp_path):
    """Placed by its place.py, called by the names of its include, on the processor of the simulator."""
    shutil.copytree(released / "unpacked" / f"caissa-{VERSION}", tmp_path / "caissa")
    base = 0x3000
    subprocess.run([sys.executable, "tools/place.py", f"{folder}caissa.rel", tmp_path / "engine", f"{base:#x}", "0xC000", "0x1000",
                    "0x02"], cwd=tmp_path / "caissa", check=True)
    (tmp_path / "caissa.i").write_text((tmp_path / "caissa/build/6502/caissa.inc").read_text().replace("$", "0x"))
    (tmp_path / "host.s").write_text(HOST)
    mos = os.environ.get("MOS", os.path.expanduser("~/Git/llvm-mos/build/bin"))
    for command in ([f"{mos}/llvm-mc", "-triple=mos", "-mcpu=mos6502", "-filetype=obj", f"--defsym=CAISSA_BASE={base}",
                     "host.s", "-o", "host.o"],
                    [f"{mos}/ld.lld", "--oformat=binary", "--image-base=0", "-Ttext=0x0800", "-e", "0", "host.o", "-o", "host"],
                    [os.environ.get("CC", "cc"), "-O2", "-std=c99", "-shared", "-fPIC", ROOT / "tests/c64.c",
                     ROOT / "tools/sim/nmos6502.c", ROOT / "tools/sim/cpu6502.c", "-o", "c64.so"]):
        subprocess.run(command, cwd=tmp_path, check=True)
    library = ctypes.CDLL(str(tmp_path / "c64.so"))
    library.memory.restype = ctypes.POINTER(ctypes.c_uint8 * 65536)
    library.run.argtypes = [ctypes.c_uint16, ctypes.c_uint64]
    memory = library.memory().contents
    for at, name in ((0x0800, "host"), (base, "engine")):
        data = (tmp_path / name).read_bytes()
        ctypes.memmove(ctypes.byref(memory, at), data, len(data))
    library.start(0x0800)
    assert library.run(0x0FFF, 100_000_000)
    assert ".".join(map(str, memory[0x0F00:0x0F03])) == VERSION and memory[0x0F03] == 0
    move_from, move_to = memory[base + 0x40 + 47:base + 0x40 + 49]
    assert move_from >> 4 in (0, 1) and move_to >> 4 in (2, 3)          # White has moved


def test_the_version_is_the_same_everywhere():
    assert re.fullmatch(r"\d+\.\d+\.\d+", VERSION)
    assert re.search(rf"^## (\[{re.escape(VERSION)}\]|v{re.escape(VERSION)}) - ", (ROOT / "CHANGELOG.md").read_text(), re.M)
    said = make(ROOT, "version")
    image = hashlib.sha256((BUILD / "core.bin").read_bytes()).hexdigest()
    assert said.returncode == 0 and said.stdout.startswith(f"Caissa {VERSION}\n") and image in said.stdout
    assert f"IMAGE_SHA256: {image}\n" in (ROOT / ".woodpecker.yml").read_text()
