# The first move

Caissa is a chess engine for the C64: one block of 6502 code and data in memory. Your program calls it, and it answers. This page goes from the release archive to a program that prints a move of the engine. You need to know 6502 assembly or C, not chess programming.

| Next | |
|---|---|
| [INTEGRATION.md](INTEGRATION.md) | a whole game, step by step |
| [API.md](API.md) | every call, field, event and number |
| [TROUBLESHOOTING.md](TROUBLESHOOTING.md) | what goes wrong, by what you see |

## 1. What you have

Unpack `caissa-VERSION.tar.gz` or `.zip`, and open a shell in the directory that comes out. You do not have to build the engine. These are the files that you use:

| File | |
|---|---|
| `build/6502/core.bin` | the engine for the usual place, `$2000` to `$7FFF`. The file has no load address |
| `build/6502/core.prg` | the same with a load address, for `LOAD"CORE",8,1` |
| `build/6502/caissa.a`, `caissa.asm`, `caissa.inc` | the names of its interface for ACME, KickAssembler and ca65 |
| `src/include/caissa_core.h` | the same for C. The other three are made from it |
| `caissa.d64` | a disk with `CHESS`, a game to play, `CORE`, and `CAISSA.REL` and `PLACE` for [another place in memory](INTEGRATION.md#at-other-addresses). `CORE BOOK` and `CAISSA.REL BOOK` have the opening book |
| `caissa-plus4.d64` | a disk for the Plus/4 with `CHESS`: `examples/game.a` with the same engine. `build/plus4/chess.prg` is that program, `platforms/plus4/game.a` what it does differently there |
| `build/6502-with-book/` | the engine with the opening book. The table of its `core.bin` is at `$C000` |
| `build/6502/caissa.rel`, `place.bin`, `tools/place.py` | the engine for other addresses, and the two tools that put it there |
| `examples/` | the programs that these pages take their code from |

In the repository the files have the same names after

<!-- repository mos-c64-clang -->
```sh
make image relocatable headers game
```

except for the directory with the book, the two disks and the game for the Plus/4, which `make release` puts into the archive. The other `make` commands of these pages work in the repository only.

`chess.prg` has runtime code of the llvm-mos SDK in it (Apache 2.0 with LLVM Exceptions). The engine has none.

## 2. The program

This is all of `examples/first.a`, for ACME:

<!-- examples/first.a -->
```
; The first move of a game by the Caissa engine, for ACME. docs/GETTING-STARTED.md explains it.
; first.asm is the same for KickAssembler and first.s for ca65: all three make the same file, first.prg.

CAISSA_BASE = $2000                     ; where the engine lies
        !source "caissa.a"              ; its names: caissa_go and so on

CHROUT = $ffd2                          ; of the KERNAL: prints the character in A

        * = $0801
        !word basic_end, 2026           ; 2026 SYS 2061
        !byte $9e
        !text "2061"
        !byte 0
basic_end:
        !word 0

start:  jsr caissa_new_game             ; the usual position, White to move
        lda #3
        sta caissa_depth                ; how far to think: 3 half-moves
        jsr caissa_go                   ; the engine thinks for White, and plays
        bne wrong                       ; A = 0: done
        jsr caissa_write_text           ; the move as e2e4, in ASCII, with a 0 at the end
        ldx #0
next:   lda caissa_text,x
        beq done
        cmp #$40
        bcc print                       ; a digit
        and #$5f                        ; a small letter: the C64 begins with capitals
print:  jsr CHROUT                      ; keeps X
        inx
        bne next                        ; always
wrong:  ora #$30                        ; the status as a digit
        jsr CHROUT
done:   rts                             ; to BASIC

        * = CAISSA_BASE
        !binary "core.bin"
```

It does four things, and every program that uses the engine does them:

1. It has the engine in memory at `CAISSA_BASE`. Here it is in the same file, so `LOAD` brings both.
2. It writes what it wants into the parameter block, 64 bytes in the engine: here `caissa_depth`.
3. It calls the engine with `JSR`: `caissa_new_game`, then `caissa_go`. The answer is in A, and 0 means done.
4. It reads the result from the parameter block: here `caissa_text`.

## 3. Assemble and run

ACME:

<!-- archive acme x64sc -->
```sh
acme -I build/6502 -f cbm -o first.prg examples/first.a
x64sc -autostartprgmode 1 -autostart first.prg
```

KickAssembler, with `examples/first.asm`:

<!-- archive java x64sc -->
```sh
java -jar KickAss.jar examples/first.asm -libdir build/6502 -o first.prg
x64sc -autostartprgmode 1 -autostart first.prg
```

ca65, with `examples/first.s`:

<!-- archive cl65 x64sc -->
```sh
cl65 -t none -Wl -D__STACKSTART__=65535 --asm-include-dir build/6502 --bin-include-dir build/6502 -o first.prg examples/first.s
x64sc -autostartprgmode 1 -autostart first.prg
```

All three make the same file, byte for byte. `x64sc` is the emulator VICE. On a disk the program is `LOAD"FIRST",8,1` and `RUN`. After a moment it prints

> E2E4

which is the move of a pawn from e2 to e4, and BASIC is back. (The option with `STACKSTART` only tells ld65 that the file may be this long.)

## The same in C

`examples/first.c` is for `mos-c64-clang` of the [llvm-mos SDK](https://github.com/llvm-mos/llvm-mos-sdk). It loads the engine from the disk that it is on itself:

<!-- archive mos-c64-clang c1541 x64sc -->
```sh
mos-c64-clang -Os -mlto-zp=0 -Isrc/include examples/first.c -l:save-basic.o -lexit-custom -o first.prg
cp caissa.d64 first.d64
c1541 first.d64 -write first.prg first
x64sc -autostart first.d64:first
```

`-mlto-zp=0` keeps the variables of your program out of the zero page, where the engine works. The two `-l` make the program return to BASIC. The part that loads the engine and looks whether it is there:

<!-- examples/first.c -->
```c
    if (!caissa_is_loaded()) {
        cbm_k_setlfs(1, *(volatile uint8_t *)0xBA, 1);  /* the drive of this program; 1: to the address in the file */
        cbm_k_setnam("CORE");
        cbm_k_load(0, 0);
        if (!caissa_is_loaded()) return 1;
    }
```

Your program has to end below `CAISSA_BASE`. The compiler does not look at that: its map or the size of the file tells you.

## The same in BASIC

`examples/example.bas`. It uses the nine calls of the [bare core](API.md#the-bare-core), with `SYS`:

<!-- examples/example.bas -->
```
10 rem the first move of a game, by the caissa core
20 if peek(56)<>32 then poke 55,0:poke 56,32:clr:rem basic ends at 8192, where the core begins
30 if peek(8224)<>67 then d=peek(186):load"core",d,1:rem then basic starts again at 10
40 b=8192:p=b+64:rem jump table, parameter block
50 for i=1 to 18:poke p+i,0:next:rem no limits, no callback, no log
60 sys b:rem init
70 poke p+8,100:rem at most 100 nodes
75 poke 792,193:rem run/stop+restore must not leave the core half-way
76 rem only if 792/793 hold the kernal's 71/254; if a cartridge moved them, set both
80 sys b+21:rem search
85 poke 792,71:rem as it was
90 if peek(p)<>0 then print"status"peek(p):end
100 f=peek(p+19):t=peek(p+20):rem from and to: 16*rank+file
110 m$=chr$(65+(f and 7))+chr$(49+int(f/16))
120 m$=m$+chr$(65+(t and 7))+chr$(49+(int(t/16) and 7))
130 s=peek(p+21)+256*peek(p+22):if s>32767 then s=s-65536
140 n=peek(p+23)+256*(peek(p+24)+256*(peek(p+25)+256*peek(p+26)))
150 print"basic plays "m$;s;n;peek(p+27)
```

<!-- archive petcat c1541 x64sc -->
```sh
petcat -w2 -o basic.prg -- examples/example.bas
cp caissa.d64 basic.d64
c1541 basic.d64 -write basic.prg basic
x64sc -autostart basic.d64:basic
```

- Line 20 keeps BASIC below `$2000`. Without it your variables run into the engine.
- A `LOAD` in a program starts it again at its first line, so line 30 looks for the `C` of the name `CAISSA` first.
- Line 30 has the drive in a variable. `LOAD"CORE",PEEK(186),1` looks for a tape: BASIC sets that byte to 1 before it reads it.
- For lines 75 and 85 see [RUN/STOP with RESTORE](INTEGRATION.md#runstop-with-restore).

## What was tried

The programs of this page run in the tests of the repository, in a simulator, and were run in VICE as PAL and NTSC. **Nothing of Caissa has been tried on a real C64.**
