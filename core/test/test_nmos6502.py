"""The processor the 6502 core is tested on: the undocumented opcodes it may use do
what their documented parts do, and no other one passes unnoticed. vice_opcodes.py
compares the same code with VICE."""
import ctypes
import itertools
import subprocess

import pytest

from test_timing import CORE, CYCLES, SIMULATOR, Cpu

SOURCES = [CORE / "6502/sim/nmos6502.c", SIMULATOR / "cpu6502.c"]
N, V, Z, C, D = 0x80, 0x40, 0x02, 0x01, 0x08
CELL, ZP_CELL, POINTER = 0x2050, 0x50, 0x40

# Opcodes by mode: zp, zp+index, abs, abs+X, abs+Y, (zp,X), (zp),Y. For the read-modify-
# writes the documented pair: change the memory at an absolute address, then use it.
ROWS = {"SLO": (0x00, 0x0E, 0x0D), "RLA": (0x20, 0x2E, 0x2D), "SRE": (0x40, 0x4E, 0x4D),
        "RRA": (0x60, 0x6E, 0x6D), "DCP": (0xC0, 0xCE, 0xCD), "ISC": (0xE0, 0xEE, 0xED)}
MODES = {0x07: 5, 0x17: 6, 0x0F: 6, 0x1F: 7, 0x1B: 7, 0x03: 8, 0x13: 8}
SAX = {0x87: 3, 0x97: 4, 0x8F: 4, 0x83: 6}
LAX = {0xA7: 3, 0xB7: 4, 0xAF: 4, 0xBF: 4, 0xA3: 6, 0xB3: 5}
IMMEDIATE = (0x0B, 0x2B, 0x4B, 0x6B, 0xCB)
ALLOWED = {base + low for base, _, _ in ROWS.values() for low in MODES} | set(SAX) | set(LAX) \
    | set(IMMEDIATE)
VALUES = [(a, m, flags) for a, m in itertools.product((0x00, 0x5A, 0x7F, 0x80, 0xFF),
                                                      (0x00, 0x01, 0x7F, 0x80, 0xC3))
          for flags in (0x20, 0x20 | N | V | Z | C)]


@pytest.fixture(scope="module")
def library(tmp_path_factory):
    path = tmp_path_factory.mktemp("cpu") / "nmos6502.so"
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-I",
                    SIMULATOR, *SOURCES, "-o", path], check=True)
    return ctypes.CDLL(str(path))


def run(step, code, memory=(), **registers):
    cpu = Cpu(pc=0x1000, sp=0xF0, status=0x20)
    for name, value in registers.items():
        setattr(cpu, name, value)
    for address, value in [(0x1000 + i, b) for i, b in enumerate(code)] + list(memory):
        cpu.mem[address] = value
    while cpu.pc < 0x1000 + len(code):
        step(ctypes.byref(cpu))
    assert cpu.pc == 0x1000 + len(code)
    return cpu


def state(cpu, address):
    return cpu.a, cpu.x, cpu.y, cpu.sp, cpu.status, cpu.mem[address]


def operand(op, x, y):
    """Its code, the cell it reaches, and whether that crosses a page."""
    mode, index = op & 0x1F, y if op & 0x1B == 0x1B or op & 0xD7 == 0x97 else x
    if op == 0xBF:
        index = y
    if mode == 0x07:
        return [ZP_CELL], ZP_CELL, False
    if mode == 0x17:
        return [(ZP_CELL - index) & 0xFF], ZP_CELL, False
    if mode == 0x03:
        return [(POINTER - x) & 0xFF], CELL, False
    if mode == 0x13:
        return [POINTER], CELL, y > 0x50
    base = CELL - (index if mode > 0x0F else 0)
    if mode == 0x1F and op != 0xBF:
        base = CELL - x
    return [base & 0xFF, base >> 8], CELL, base >> 8 != CELL >> 8


def test_every_opcode_does_what_its_parts_do(library):
    step, plain = library.nmos6502_step, library.cpu6502_step
    for x, y in ((0x03, 0x05), (0x60, 0x71)):
        for op in sorted(ALLOWED - set(IMMEDIATE)):
            code, cell, crosses = operand(op, x, y)
            pointer = CELL - (y if op & 0x1F == 0x13 else 0)
            at = [cell & 0xFF, cell >> 8]
            if op in SAX:
                cycles = SAX[op]
            elif op in LAX:
                cycles = LAX[op] + crosses
            else:
                cycles = MODES[op & 0x1F]
                _, change, use = ROWS[next(n for n, r in ROWS.items() if r[0] == op & 0xE0)]
            for a, m, flags in VALUES:
                memory = [(POINTER, pointer & 0xFF), (POINTER + 1, pointer >> 8), (cell, m)]
                registers = dict(a=a, x=x, y=y, status=flags)
                got = run(step, [op] + code, memory, **registers)
                if op in SAX:
                    expected = a, x, y, 0xF0, flags, a & x
                elif op in LAX:
                    expected = state(run(plain, [0xAE] + at + [0xAD] + at, memory, **registers),
                                     cell)
                else:
                    expected = state(run(plain, [change] + at + [use] + at, memory, **registers),
                                     cell)
                assert state(got, cell) == expected, (hex(op), a, m, flags)
                assert got.cycles == cycles, hex(op)


def test_immediate_opcodes(library):
    step, plain = library.nmos6502_step, library.cpu6502_step
    for (a, m, flags), x in itertools.product(VALUES, (0x00, 0x6E, 0xFF)):
        registers = dict(a=a, x=x, y=9, status=flags)

        def parts(code, **changed):
            return run(plain, code, **{**registers, **changed})
        anded = parts([0x29, m])
        anc = anded.status & ~C | (anded.a >> 7)
        ror = parts([0x29, m, 0x6A])            # ARR: AND, ROR, then C and V of its own
        arr = ror.status & ~(C | V) | (ror.a >> 6 & 1) | ((ror.a >> 6 ^ ror.a >> 5) & 1) << 6
        compared = parts([0xC9, m], a=a & x)
        for op, result in ((0x0B, (anded.a, x, anc)), (0x2B, (anded.a, x, anc)),
                           (0x4B, (parts([0x29, m, 0x4A]).a, x, parts([0x29, m, 0x4A]).status)),
                           (0x6B, (ror.a, x, arr)),
                           (0xCB, (a, ((a & x) - m) & 0xFF, compared.status))):
            got = run(step, [op, m], **registers)
            assert (got.a, got.x, got.status) == result, (hex(op), a, x, m, flags)
            assert got.y == 9 and got.cycles == 2


def test_the_hooks_see_every_access(library):
    seen = []
    kind = ctypes.CFUNCTYPE(ctypes.c_uint8, ctypes.c_void_p, ctypes.c_uint16)
    store = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint8)
    code = {0x1000: 0xCF, 0x1001: 0x12, 0x1002: 0xD0, 0xD012: 0x40}
    read = kind(lambda _, address: seen.append(address) or code[address])
    write = store(lambda _, address, value: seen.append((address, value)))
    cpu = Cpu(pc=0x1000, a=0x3F, status=0x20, read_hook=ctypes.cast(read, ctypes.c_void_p),
              write_hook=ctypes.cast(write, ctypes.c_void_p))
    library.nmos6502_step(ctypes.byref(cpu))
    assert seen == [0x1000, 0x1001, 0x1002, 0xD012, (0xD012, 0x3F)]
    assert cpu.status == 0x20 | Z | C


def test_every_other_undocumented_opcode_stops_the_program(tmp_path):
    (tmp_path / "one.c").write_text("""
        #include <stdlib.h>
        #include "nmos6502.h"
        static cpu6502_t c;
        int main(int argc, char **argv)
        {
            for (int i = 1; i < argc; i++) {
                cpu6502_reset(&c);
                c.pc = 0x1000;
                c.mem[0x1000] = atoi(argv[i]) & 0xFF;
                c.status |= atoi(argv[i]) >> 8;
                nmos6502_step(&c);
            }
        }""")
    subprocess.run(["cc", "-O1", "-I", SIMULATOR, "-I", CORE / "6502/sim", tmp_path / "one.c",
                    *SOURCES, "-o", tmp_path / "one"], check=True)

    def refused(*cases):
        done = subprocess.run([tmp_path / "one", *map(str, cases)], capture_output=True, text=True)
        return done.returncode == 1 and f"opcode {cases[0] & 0xFF:02X} at 1000" in done.stderr
    documented = {op for op in range(256) if CYCLES[op] != "-"}
    assert not refused(*sorted(documented | ALLOWED))
    for op in set(range(256)) - documented - ALLOWED:
        assert refused(op), hex(op)
    for op in (0x6B, 0x67, 0xE7):       # decimal mode
        assert refused(op | D << 8), hex(op)
