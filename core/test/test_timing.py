"""The 6502 timing kernels: the simulator's cycle counts, and that each kernel does
what the C evaluation does, within the limits set for all three."""
import ctypes
import random
import subprocess

import pytest

from test_perft import CORE

SIMULATOR = CORE.parent / "tools" / "fast6502_bridge"
TIMING = CORE / "6502" / "timing"
KERNELS = ("hand", "net8", "net16")

# Cycles of the documented NMOS opcodes by high and low digit, without the extra
# ones for page crossings and taken branches; "-" is undocumented.
CYCLES = """
    7 6 - - - 3 5 - 3 2 2 - - 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
    6 6 - - 3 3 5 - 4 2 2 - 4 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
    6 6 - - - 3 5 - 3 2 2 - 3 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
    6 6 - - - 3 5 - 4 2 2 - 5 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
    - 6 - - 3 3 3 - 2 - 2 - 4 4 4 -
    2 6 - - 4 4 4 - 2 5 2 - - 5 - -
    2 6 2 - 3 3 3 - 2 2 2 - 4 4 4 -
    2 5 - - 4 4 4 - 2 4 2 - 4 4 4 -
    2 6 - - 3 3 5 - 2 2 2 - 4 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
    2 6 - - 3 3 5 - 2 2 2 - 4 4 6 -
    2 5 - - - 4 6 - 2 4 - - - 4 7 -
""".split()
BRANCHES = {0x10: 0x80, 0x50: 0x40, 0x90: 0x01, 0xD0: 0x02}     # by the flag that must be clear


class Cpu(ctypes.Structure):
    _fields_ = [("pc", ctypes.c_uint16), ("a", ctypes.c_uint8), ("x", ctypes.c_uint8),
                ("y", ctypes.c_uint8), ("sp", ctypes.c_uint8), ("status", ctypes.c_uint8),
                ("mem", ctypes.c_uint8 * 65536), ("cycles", ctypes.c_uint64),
                ("read_hook", ctypes.c_void_p), ("write_hook", ctypes.c_void_p),
                ("hook_ctx", ctypes.c_void_p)]


@pytest.fixture(scope="module")
def step(tmp_path_factory):
    """Runs instructions from an address; returns the cycles and the processor."""
    library = tmp_path_factory.mktemp("cpu") / "cpu6502.so"
    subprocess.run(["cc", "-O2", "-shared", "-fPIC", SIMULATOR / "cpu6502.c", "-o", library],
                   check=True)
    simulator = ctypes.CDLL(str(library))

    def run(code, at=0x1000, count=1, memory=(), **registers):
        cpu = Cpu(pc=at, sp=0xF0, status=0x20)
        for name, value in registers.items():
            setattr(cpu, name, value)
        for address, value in [(at + i, b) for i, b in enumerate(code)] + list(memory):
            cpu.mem[address] = value
        for _ in range(count):
            simulator.cpu6502_step(ctypes.byref(cpu))
        return cpu.cycles, cpu
    return run


def test_cycles_of_every_opcode(step):
    """Operands of 0x10 and 0x2010: no index crosses a page and no branch is taken."""
    documented = [op for op in range(256) if CYCLES[op] != "-"]
    assert len(documented) == 151
    for op in documented:
        flags = 0x20
        if op & 0x1F == 0x10:           # keep it from branching
            flags |= BRANCHES.get(op, 0)
        cycles, _ = step([op, 0x10, 0x20], status=flags, x=1, y=1)
        assert cycles == int(CYCLES[op]), hex(op)


def test_page_crossings(step):
    """Reads pay for a crossing, writes and read-modify-writes never do."""
    pointer = [(0x10, 0xF0), (0x11, 0x20)]
    for op, index in [(o, "x") for o in (0x1D, 0x3D, 0x5D, 0x7D, 0xBD, 0xBC, 0xDD, 0xFD)] + \
                     [(o, "y") for o in (0x19, 0x39, 0x59, 0x79, 0xB9, 0xBE, 0xD9, 0xF9)]:
        assert step([op, 0xF0, 0x20], **{index: 0x0F})[0] == 4, hex(op)
        assert step([op, 0xF0, 0x20], **{index: 0x10})[0] == 5, hex(op)
    for op in (0x11, 0x31, 0x51, 0x71, 0xB1, 0xD1, 0xF1):
        assert step([op, 0x10], memory=pointer, y=0x0F)[0] == 5, hex(op)
        assert step([op, 0x10], memory=pointer, y=0x10)[0] == 6, hex(op)
    for op, index, cycles in ((0x9D, "x", 5), (0x99, "y", 5), (0xFE, "x", 7), (0xDE, "x", 7),
                              (0x1E, "x", 7), (0x3E, "x", 7), (0x5E, "x", 7), (0x7E, "x", 7)):
        for offset in (0x0F, 0x10):
            assert step([op, 0xF0, 0x20], **{index: offset})[0] == cycles, hex(op)
    for offset in (0x0F, 0x10):
        assert step([0x91, 0x10], memory=pointer, y=offset)[0] == 6


def test_branches(step):
    """2 cycles, 3 if taken, 4 if taken to another page than the next instruction's."""
    for op, flag in BRANCHES.items():
        for opcode, taken, not_taken in ((op, 0, flag), (op | 0x20, flag, 0)):
            for at, distance, cycles in ((0x1000, 0x10, 3), (0x10F0, 0x0D, 3), (0x10F0, 0x0E, 4),
                                         (0x10FE, 0x00, 3), (0x1010, 0xEE, 3), (0x1010, 0xED, 4)):
                assert step([opcode, distance], at=at, status=0x20 | not_taken)[0] == 2
                spent, cpu = step([opcode, distance], at=at, status=0x20 | taken)
                assert spent == cycles, (hex(opcode), hex(at), distance)
                assert cpu.pc == at + 2 + distance - (256 if distance > 127 else 0)


def test_cycles_of_a_known_sequence(step):
    """LDX #3; loop: LDA $20FE,X; STA $30,X; DEX; BNE loop; JSR to an RTS.

    2 for LDX; each round 4 + 4 + 2 + 3, with 1 more for X = 3 and 2, where the
    read crosses a page, and 1 less for the last branch; 12 for JSR and RTS."""
    code = [0xA2, 3, 0xBD, 0xFE, 0x20, 0x95, 0x30, 0xCA, 0xD0, 0xF8, 0x20, 0x00, 0x15]
    cycles, cpu = step(code, count=1 + 3 * 4 + 2, memory=[(0x1500, 0x60), (0x2101, 7)])
    assert cpu.pc == 0x100D and cpu.mem[0x33] == 7
    assert cycles == 2 + 3 * 13 + 2 - 1 + 12


# ---- kernels ----

EDGES = [
    "startpos",
    "fen 4k3/8/8/8/8/8/8/4K3 w - - 0 1",
    "fen R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1",          # over the limit
    "fen Kbnn1kb1/PP1q4/q4q2/2q4q/4q3/1q4q1/3q4/r6r b - - 0 1",
    "fen 4k3/8/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1",
    "fen 4knnn/nnnnnnn1/8/8/8/8/1NNNNNNN/NNN1K3 w - - 0 1",
    "fen 2b1kb2/bbbbbbbb/8/8/8/8/BBBBBBBB/2B1KB2 w - - 0 1",
    "fen r3k2r/rrrrrrrr/8/8/8/8/RRRRRRRR/R3K2R b - - 0 1",
    "fen 4k3/8/P7/P6p/P6p/P6p/P6p/4K3 w - - 0 1",
    "fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "fen n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",
]


@pytest.fixture(scope="module", params=KERNELS)
def kernel(request):
    """(evaluation, its build directory)"""
    build = f"build/{request.param}"
    made = subprocess.run(["make", "-s", "-C", str(CORE), f"EVAL={request.param}",
                           f"{build}/run_timing", f"{build}/kernel.bin",
                           f"{build}/kernel.size"],
                          capture_output=True, text=True)
    assert made.returncode == 0, made.stdout + made.stderr
    return request.param, CORE / build


def run(build, kernel, positions, nodes):
    return subprocess.run([build / "run_timing", kernel, positions, str(nodes)],
                          capture_output=True, text=True)


def test_kernel_does_what_the_model_does(kernel, tmp_path):
    """On 500 positions of self-play and the edges above: the state after every
    update of a short search, and the score of every evaluation. run_timing also
    compares scores for states beyond those of play."""
    _, build = kernel
    subprocess.run(["make", "-s", "-C", str(CORE), "EVAL=net8", "build/net8/model"], check=True)
    subprocess.run([CORE / "build/net8/model", "gen", "11", "60", "100", tmp_path / "records",
                    tmp_path / "moves"], check=True)
    games = [line.split()[2:] for line in (tmp_path / "moves").read_text().splitlines()]
    rng = random.Random(11)
    chosen = rng.sample([(g, n) for g in games for n in range(2, len(g))], 500)
    lines = EDGES + ["startpos moves " + " ".join(g[:n]) for g, n in chosen]
    (tmp_path / "positions").write_text("\n".join(lines) + "\n")
    result = run(build, build / "kernel", tmp_path / "positions", 40)
    assert result.returncode == 0, result.stderr
    assert f"{len(lines)} positions" in result.stdout


def test_kernel_keeps_to_the_limits(kernel):
    """2 KB of code, 48 bytes of zero page, nothing at the I/O addresses. The
    assembler, told to assemble for the NMOS 6502, refuses undocumented opcodes."""
    name, build = kernel
    listing = (build / "kernel.size").read_text()
    sections = {f[0]: (int(f[1]), int(f[2])) for f in map(str.split, listing.splitlines())
                if len(f) == 3 and f[0].startswith(".") and f[0] != ".comment"}
    assert 0 < sections[".text"][0] <= 2048
    assert all(start + size <= 0xA000 for size, start in sections.values())
    if name != "net16":         # which the spec lets grow if the whole still fits
        assert sections[".rodata"][0] + sections.get(".work", (0, 0))[0] <= 8192
    symbols = dict(reversed(line.split()[-3::2])
                   for line in (build / "kernel.sym").read_text().splitlines()
                   if len(line.split()) == 3)
    assert 0 < int(symbols["zp_end"], 16) - 2 <= 48


@pytest.mark.parametrize("wrong,offset", [
    # A weight of a pawn on e4.
    ("state", {"hand": 0x34, "net8": 28 * 8, "net16": 28 * 16}),
    # What only an evaluation reads. hand: a white knight's middlegame value with two
    # moves; net8: the first product table at full activation; net16: the middle of PRODUCT.
    ("score", {"hand": 0x1202, "net8": 768 * 8 + 127, "net16": 768 * 16 + 200}),
])
def test_a_wrong_kernel_is_noticed(kernel, tmp_path, wrong, offset):
    """One table entry off by one is an error, not a slightly different result. The
    weights begin the tables, 2 KB after the start of the code."""
    name, build = kernel
    program = bytearray((build / "kernel.bin").read_bytes())
    program[0x800 + offset[name]] ^= 1
    (tmp_path / "kernel.bin").write_bytes(program)
    (tmp_path / "kernel.sym").write_text((build / "kernel.sym").read_text())
    (tmp_path / "positions").write_text("startpos\n")
    good = run(build, build / "kernel", tmp_path / "positions", 200)
    bad = run(build, tmp_path / "kernel", tmp_path / "positions", 200)
    assert good.returncode == 0, good.stderr
    assert bad.returncode == 1 and f"kernel's {wrong} is wrong near" in bad.stderr


def test_a_missing_toolchain_is_an_error():
    made = subprocess.run(["make", "-C", str(CORE), "EVAL=net8", "MOS=/nowhere", "-W",
                           "6502/timing/net8.s", "build/net8/kernel.elf"],
                          capture_output=True, text=True)
    assert made.returncode != 0
    assert "need the llvm-mos toolchain, not found in /nowhere" in made.stderr
