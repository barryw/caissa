#!/usr/bin/env python3
"""The engine placed in a C64 by tools/place.s, in VICE, outside `make test`.

    python3 tests/vice_place.py [--x64sc PATH]      or X64SC=PATH; about a minute

A program with the file of `make relocatable` in it is started from a disk. It places the engine, switches out the ROMs
that lie over it, and searches, first 100 nodes and then until an interrupt calls stop, while an interrupt comes 60
times a second: the KERNAL's, or its own where the KERNAL is out. It has three places: that of BOS64's plan, with both
ROMs in; the engine as high as it goes, up to $CFFF, without BASIC; and memory and table from $E000 on without the
KERNAL. The image has to be that of tools/place.py, the first search that of the simulator."""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import chess

import places
from exact import ask
from test_embed import code
from test_shadow import BUILD, ROOT, make
from vice_check import RESULT, Vice, result

sys.path.insert(0, str(ROOT / "tools"))
import place  # noqa: E402

FILE = 0x1000                           # where the program has the file
RESULTS = 0x0FC0
NODES, TICKS = 100, 120                 # of the first search, and when the second one ends
LATE = 100_000 // 16_421 + 2            # interrupts from the call of stop to the end, at most
# BOOK and TT_KB; BASE, WORK, TT, ZP; what is in $01. The file is in place, below it, and below it with an overlap.
PLACES = {"BOS64's plan, both ROMs in": ((1, 4), 0x1000, 0x7000, 0x8000, 0x02, 0x37),
          "up to $CFFF, BASIC out": ((0, 4), 0x7800, 0x1000, 0x2000, 0x37, 0x36),
          "memory from $E000 on, BASIC and KERNAL out": ((0, 2), 0x2000, 0xE000, 0xF000, 0xA7, 0x35)}

HOST = """
        .set BLOCK, 0x57                ; of BASIC, which has nothing to do now
        .set CALLBACK, BASE+0x4D
        .text
        .byte 0x0B, 0x08, 0x0A, 0x00, 0x9E, 0x32, 0x30, 0x36, 0x31, 0, 0, 0     ; 10 SYS2061
        ldx #8
1:      lda where,x
        sta BLOCK,x
        dex
        bpl 1b
        ldx #BLOCK
        jsr placer
        sta placed_status
placed: bne placed                      ; the monitor looks at the image here

        sei
        lda #PORT
        sta 0x01
        .if PORT == 0x35                ; what the KERNAL's ROM had there
        lda #<own
        ldx #>own
        sta 0xFFFE
        stx 0xFFFF
        lda #<nothing
        ldx #>nothing
        sta 0xFFFA
        stx 0xFFFB
        .else
        lda 0x0314
        ldx 0x0315
        sta old+1
        stx old+2
        lda #<hook
        ldx #>hook
        sta 0x0314
        stx 0x0315
        .endif
        cli

        jsr BASE                        ; init
        lda #NODES
        sta BASE+0x48
        lda ticks
        sta began
        jsr BASE+0x15                   ; search
        ldx #0
        jsr keep
        lda ticks
        sec
        sbc began
        sta lasted
        lda #0
        sta BASE+0x48
        lda #32                         ; as good as no limit
        sta BASE+0x4C
        lda #TICKS
        sta left
        jsr BASE+0x15
        ldx #10
        jsr keep
finished:
        jmp finished

; Status and answer.
keep:   lda BASE+0x40
        sta first,x
        ldy #0
1:      lda BASE+0x53,y
        sta first+1,x
        inx
        iny
        cpy #9
        bne 1b
        rts

; The interrupt: 60 times a second. It has registers and memory of its own, nothing in the zero page.
tick:   inc ticks
        lda left
        beq 1f
        dec left
        bne 2f
        inc ordered
        jmp BASE+0x18                   ; stop, wherever the engine is
1:      lda ordered
        beq 2f
        inc overtime
2:      rts
        .if PORT == 0x35
own:    pha
        lda 0xDC0D
        jsr tick
        pla
nothing:
        rti
        .else
hook:   jsr tick                        ; the KERNAL has saved the registers
old:    jmp 0
        .endif

where:  .word FILE, BASE, WORK, TT
        .byte ZP
ticks:  .byte 0
began:  .byte 0
left:   .byte 0
ordered:
        .byte 0
placer: .incbin "place.bin"
        .org RESULTS-0x0801             ; an error if the program is too long
placed_status:
        .byte 0xFF
lasted: .byte 0
overtime:                               ; interrupts after stop
        .byte 0
first:  .fill 20
        .org FILE-0x0801
        .incbin "caissa.rel"
"""


def build(where, files, routine, variant, base, work, table, zp, port):
    """A disk with the program, and where in it the monitor stops."""
    (where / "caissa.rel").write_bytes(files[variant])
    (where / "place.bin").write_bytes(routine)
    (where / "host.s").write_text(HOST)
    mos = Path(os.environ.get("MOS") or Path.home() / "Git/llvm-mos/build/bin")
    values = {"BASE": base, "WORK": work, "TT": table, "ZP": zp, "PORT": port, "FILE": FILE, "RESULTS": RESULTS,
              "NODES": NODES, "TICKS": TICKS}
    subprocess.run([mos / "llvm-mc", "-triple=mos", "-mcpu=mos6502", "-filetype=obj", f"-I{where}", where / "host.s",
                    *(f"--defsym={name}={value}" for name, value in values.items()), "-o", where / "host.o"], check=True)
    subprocess.run([mos / "ld.lld", "--image-base=0", "-e", "0", "--section-start=.text=0x0801", where / "host.o",
                    "-o", where / "host.elf"], check=True)
    subprocess.run([mos / "llvm-objcopy", "-O", "binary", where / "host.elf", where / "host.bin"], check=True)
    (where / "host.prg").write_bytes(b"\x01\x08" + (where / "host.bin").read_bytes())
    subprocess.run([os.environ.get("C1541", "c1541"), "-format", "place,64", "d64", where / "place.d64", "-write",
                    where / "host.prg", "place"], check=True, capture_output=True)
    said = subprocess.run([mos / "llvm-nm", where / "host.elf"], check=True, capture_output=True, text=True).stdout
    return {line.split()[2]: int(line.split()[0], 16) for line in said.splitlines()}


def check(x64sc, model, where, files, routine, variant, base, work, table, zp, port):
    names = build(where, files, routine, variant, base, work, table, zp, port)
    vice = Vice(x64sc, model, "place", where, where / "place.d64")
    try:
        vice.run_to(names["placed"])
        assert vice.read(names["placed_status"], 1) == b"\0", "the routine refuses"
        image = place.place(files[variant], base, work, table, zp)
        vice.monitor.cmd("bank ram")
        found = b"".join(vice.read(base + at, min(256, len(image) - at)) for at in range(0, len(image), 256))
        assert found == image, "the image is not that of place.py"
        vice.monitor.cmd("bank cpu")
        vice.run_to(names["finished"])
        lasted, overtime = vice.read(names["lasted"], 2)
        kept = vice.read(names["first"], 20)
    finally:
        vice.close()
    linked = places.link(where / "link", variant, base, work, table, zp)
    assert linked == image
    program = BUILD / ("core_sim" if variant[1] == 4 else f"core_sim-tt{variant[1]}")
    answer = ask([program, where / "link/core"], ["new", "position startpos", f"go nodes {NODES}"])[0]
    assert kept[0] == 0 and RESULT.unpack(kept[1:10]) == result(answer, []), f"{kept.hex()} {answer}"
    move, _, nodes, _ = RESULT.unpack(kept[11:])
    assert kept[10] == 0 and move in [int(code(m), 16) for m in chess.Board().legal_moves] and nodes > NODES
    assert lasted > 15 and overtime <= LATE, f"{lasted} {overtime}"
    return (f"image as by place.py, 100 nodes as in the simulator with {lasted} interrupts meanwhile, then "
            f"{nodes} nodes until stop from the interrupt, {overtime} interrupts later")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--x64sc", default=os.environ.get("X64SC", "x64sc"))
    x64sc = parser.parse_args().x64sc
    made = make("image", "build/6502/core_sim", "build/6502/core_sim-tt2")
    if made.returncode:
        sys.exit(made.stdout + made.stderr)
    with tempfile.TemporaryDirectory() as directory:
        files, routine = places.files(directory)
        for n, (name, where) in enumerate(PLACES.items()):
            for model in ("pal", "ntsc"):
                folder = Path(directory) / f"{model}{n}"
                folder.mkdir()
                print(f"{model}, {name}: {check(x64sc, model, folder, files, routine, *where)}", flush=True)
    print("placed in VICE: no difference")


if __name__ == "__main__":
    main()
