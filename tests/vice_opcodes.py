#!/usr/bin/env python3
"""Compares tools/sim/nmos6502.c with VICE, outside `make test`.

    python3 tests/vice_opcodes.py [--x64sc PATH]      or X64SC=PATH, and MOS=PATH of llvm-mos

One 6502 program tries every allowed undocumented opcode in every addressing mode with
8 values of A and of the operand, 4 of X, 3 of Y and 8 sets of flags, page crossings
included. It folds A, X, Y, P, memory and the cycles of each try into three sums per
opcode. The cycles come from a CIA timer, which the simulator gets through its memory
hooks. The same program runs in both; the sums must agree."""
import argparse
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/match"))
from vice_colossus import _Monitor      # noqa: E402

MOS = pathlib.Path(os.environ.get("MOS") or pathlib.Path.home() / "Git/llvm-mos/build/bin")
SIM = ROOT / "tools/sim"
RESULTS, FINISHED = 0xC000, 0xC3FF

# Addressing modes: immediate, zp, zp+index, abs, abs+index, (zp,X), (zp),Y.
IMM, ZP, ZPI, ABS, ABI, IX, IY = range(7)
RMW = {ZP: 0x07, ZPI: 0x17, ABS: 0x0F, IX: 0x03, IY: 0x13}
CASES = [("ANC", 0x0B, IMM, 0), ("ANC", 0x2B, IMM, 0), ("ALR", 0x4B, IMM, 0),
         ("ARR", 0x6B, IMM, 0), ("SBX", 0xCB, IMM, 0)]
for name, base in (("SLO", 0x00), ("RLA", 0x20), ("SRE", 0x40), ("RRA", 0x60),
                   ("DCP", 0xC0), ("ISC", 0xE0)):
    CASES += [(name, base + low, mode, 0) for mode, low in RMW.items()]
    CASES += [(name, base + 0x1F, ABI, 0), (name, base + 0x1B, ABI, 1)]
CASES += [("SAX", op, mode, 1) for op, mode in ((0x87, ZP), (0x97, ZPI), (0x8F, ABS), (0x83, IX))]
CASES += [("LAX", op, mode, 1) for op, mode in ((0xA7, ZP), (0xB7, ZPI), (0xAF, ABS), (0xBF, ABI),
                                               (0xA3, IX), (0xB3, IY))]

PROGRAM = """
        .set cell, 0xC403
        .set zcell, 0x50
        .set pointer, 0x60
        .set t, 0x02
        .set ia, 0x03
        .set ix, 0x04
        .set iy, 0x05
        .set im, 0x06
        .set ip, 0x07
        .set va, 0x08
        .set index, 0x0D
        .set out, 0x10          ; a, x, y, p, memory, memory, cycles
        .set sum, 0x18
        .set nop_time, 0x1C
        .text
        .word 0x080B, 10        ; 10 SYS 2061
        .byte 0x9E, 0x32, 0x30, 0x36, 0x31, 0, 0, 0
start:  sei
        lda #0
        sta 0xD011              ; no screen, so no cycles stolen
        sta 0xD015
        ldx #3
1:      bit 0xD011              ; let the frame that has begun end
        bpl 1b
2:      bit 0xD011
        bmi 2b
        dex
        bne 1b
        lda #0x7F
        sta 0xDC0D
        sta 0xDD0D
        lda #0xEA
        sta slot
        sta slot+1
        sta slot+2
        ldx #0
        stx va
        stx ix
        stx iy
        stx ip
        jsr try
        lda out+6
        sta nop_time
        lda #0
        sta t
next_op:
        lda #0
        sta sum
        sta sum+1
        sta sum+2
        lda #7
        sta ia
a_loop: lda #3
        sta ix
x_loop: lda #2
        sta iy
y_loop: lda #7
        sta im
m_loop: lda #7
        sta ip
p_loop: jsr build
        jsr try
        lda nop_time
        sec
        sbc out+6
        sta out+6
        ldx #6
fold:   lda out,x
        clc
        adc sum
        sta sum
        adc sum+1
        sta sum+1
        adc sum+2
        sta sum+2
        dex
        bpl fold
        dec ip
        bpl p_loop
        dec im
        bpl m_loop
        dec iy
        bpl y_loop
        dec ix
        bpl x_loop
        dec ia
        bpl a_loop
        lda t
        asl
        asl
        tax
        lda sum
        sta 0xC000,x
        lda sum+1
        sta 0xC001,x
        lda sum+2
        sta 0xC002,x
        inc t
        lda t
        cmp #COUNT
        bne next_op
        lda #0xA5
        sta 0xC3FF
halt:   jmp halt

build:  ldx t
        ldy im
        lda values,y
        sta cell
        sta zcell
        lda opcodes,x
        sta slot
        lda #0xEA
        sta slot+2
        ldy ix
        lda xs,y
        sta index
        lda indexes,x
        beq 1f
        ldy iy
        lda ys,y
        sta index
1:      lda #<cell
        sta pointer
        lda #>cell
        sta pointer+1
        lda modes,x
        asl
        tax
        lda builders,x
        sta go+1
        lda builders+1,x
        sta go+2
go:     jmp 0
imm:    lda zcell
        sta slot+1
        rts
zp:     lda #zcell
        sta slot+1
        rts
zpi:    lda #zcell
        sec
        sbc index
        sta slot+1
        rts
abs:    lda #<cell
        sta slot+1
        lda #>cell
        sta slot+2
        rts
abi:    lda #<cell
        sec
        sbc index
        sta slot+1
        lda #>cell
        sbc #0
        sta slot+2
        rts
ix_:    ldy ix
        lda #pointer
        sec
        sbc xs,y
        sta slot+1
        rts
iy_:    ldy iy
        lda #<cell
        sec
        sbc ys,y
        sta pointer
        lda #>cell
        sbc #0
        sta pointer+1
        lda #pointer
        sta slot+1
        rts

try:    ldy ia
        lda values,y
        sta va
        lda #0xFF
        sta 0xDD04
        sta 0xDD05
        ldy ip
        lda flags,y
        pha
        ldy ix
        ldx xs,y
        ldy iy
        lda ys,y
        tay
        lda #0x11
        sta 0xDD0E              ; loads the timer and starts it
        lda va
        plp
slot:   .byte 0xEA, 0xEA, 0xEA
        php
        sta out
        lda 0xDD04
        sta out+6
        stx out+1
        sty out+2
        pla
        sta out+3
        lda cell
        sta out+4
        lda zcell
        sta out+5
        cld
        rts

values: .byte 0x00, 0x01, 0x7F, 0x80, 0xFF, 0x55, 0xAA, 0xC3
xs:     .byte 0x00, 0x03, 0x55, 0xFF
ys:     .byte 0x00, 0x04, 0xAA
flags:  .byte 0x24, 0x25, 0x64, 0x65, 0xA6, 0xA7, 0xE6, 0xE7
builders: .word imm, zp, zpi, abs, abi, ix_, iy_
"""

RUNNER = """
#include <stdio.h>
#include <stdlib.h>
#include "nmos6502.h"
static uint64_t started;
static uint8_t in(cpu6502_t *c, uint16_t a)
{
    if (a == 0xD011) return c->cycles / 9000 % 2 << 7;
    return a == 0xDD04 ? 0xFF - (c->cycles - started) : c->mem[a];
}
static void out(cpu6502_t *c, uint16_t a, uint8_t v)
{
    if (a == 0xDD0E) started = c->cycles;
    c->mem[a] = v;
}
int main(int argc, char **argv)
{
    static cpu6502_t c;
    FILE *f = fopen(argv[argc - 1], "rb");
    fread(c.mem + 0x0801, 1, 0x8000, f);
    cpu6502_reset(&c);
    c.pc = 0x080D;
    c.read_hook = in;
    c.write_hook = out;
    while (c.mem[0xC3FF] != 0xA5) nmos6502_step(&c);
    fprintf(stderr, "%llu cycles\\n", (unsigned long long)c.cycles);
    fwrite(c.mem + 0xC000, 1, 0x3FF, stdout);
    return 0;
}
"""


def assemble(where):
    def table(name, column):
        return f"{name}: .byte " + ", ".join(str(c[column]) for c in CASES) + "\n"
    source = PROGRAM + table("opcodes", 1) + table("modes", 2) + table("indexes", 3)
    (where / "t.s").write_text(source.replace("#COUNT", f"#{len(CASES)}"))
    subprocess.run([MOS / "llvm-mc", "-triple=mos", "-mcpu=mos6502x", "-filetype=obj",
                    where / "t.s", "-o", where / "t.o"], check=True)
    subprocess.run([MOS / "ld.lld", "--image-base=0", "-e", "0", "--section-start=.text=0x0801",
                    where / "t.o", "-o", where / "t.elf"], check=True)
    subprocess.run([MOS / "llvm-objcopy", "-O", "binary", where / "t.elf", where / "t.bin"],
                   check=True)
    program = (where / "t.bin").read_bytes()
    (where / "t.prg").write_bytes(b"\x01\x08" + program)


def simulate(where):
    (where / "run.c").write_text(RUNNER)
    subprocess.run(["cc", "-O2", "-I", SIM, where / "run.c", SIM / "nmos6502.c",
                    SIM / "cpu6502.c", "-o", where / "run"], check=True)
    return subprocess.run([where / "run", where / "t.bin"], check=True, capture_output=True).stdout


def vice(where, x64sc):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    process = subprocess.Popen(
        [x64sc, "-default", "-remotemonitor", "-remotemonitoraddress", f"ip4://127.0.0.1:{port}",
         "-keepmonopen", "-jamaction", "1", "-warp", "-speed", "0", "+sound", "-console",
         "-autostart", str(where / "t.prg")],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        monitor = _Monitor("127.0.0.1", port, 60.0, 60.0)

        def read(address, count):
            text = monitor.cmd(f"m {address:04x} {address + count - 1:04x}")
            data = []
            for line in re.findall(r"C:[0-9a-f]{4}((?: +[0-9a-f]{2}\b)+)", text):
                data += [int(h, 16) for h in line.split()[:16]]
            return bytes(data[:count])

        deadline = time.monotonic() + 600
        while read(FINISHED, 1) != b"\xA5":
            if process.poll() is not None or time.monotonic() > deadline:
                raise SystemExit("VICE did not finish the program")
            monitor.resume()
            time.sleep(2)
            monitor.sync_prompt()
        return b"".join(read(RESULTS + i, 16) for i in range(0, 4 * len(CASES) + 15 & ~15, 16))
    finally:
        process.terminate()
        process.wait()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--x64sc", default=os.environ.get("X64SC", "x64sc"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        where = pathlib.Path(directory)
        assemble(where)
        ours, theirs = simulate(where), vice(where, args.x64sc)
    wrong = 0
    for i, (name, op, _, _) in enumerate(CASES):
        a, b = ours[4 * i:4 * i + 3], theirs[4 * i:4 * i + 3]
        wrong += a != b
        print(f"{name} {op:02X}  simulator {a.hex()}  VICE {b.hex()}  {'ok' if a == b else 'WRONG'}")
    print(f"{len(CASES)} opcodes, {8 * 4 * 3 * 8 * 8} tries each, {wrong} wrong")
    return wrong != 0


if __name__ == "__main__":
    sys.exit(main())
