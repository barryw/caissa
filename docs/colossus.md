# Colossus Chess 4.0

Colossus runs in a fast simulator, from two memory snapshots of it waiting for input. The matches are played by `tools/match/colossus.py`. Colossus's files are not in the repository, and without them the tests that play it are skipped.

## Its files

Make the two snapshots, `build/colossus_extract/runtime/ready.ram.bin` and `ready_cpu.ram.bin`, from its disk image, with a VICE that has an MCP server and runs as `x64sc -mcpserver -mcpserverport 6510`:

```sh
python3 tools/match/dump_colossus_runtime.py --d64 COLOSSUS.D64
python3 tools/match/dump_colossus_runtime.py --bank cpu --tag ready_cpu --no-boot
```

The program is `COLOSSUS 4.0-D` on the disk; for an image that names it otherwise there is `--program`. No two snapshots are the same: clocks, the stack, the line of LOAD in BASIC's input buffer and memory that Colossus never writes differ. In four games from an old and a new snapshot the moves were the same, and a few of them took another time, for its clock stood elsewhere.

## The simulator

`tools/match/fastcolossus.c` adds to `tools/sim/cpu6502.c` what Colossus needs of a C64: ROM and I/O banking by `$01`, the timers of CIA 1 with the interrupt 60 times a second, and the raster. `tools/match/match_fast.py` drives it over a line protocol. `make all` builds it.

**Checked against VICE** on 2026-06-17: stepped from the same snapshot, program counter and registers were the same for at least 6,000 instructions. `1. e4` is answered with `e7e5`, as in VICE. The tool for that, `vice_diff.py`, went after commit `b89fa4a`.

## Verified Control Bytes

- `$B407`: opening book enabled flag. `1` is enabled, `0` disables the book.
- `$B413`: UI "Line depth" value. Default is `2`, valid range appears to be `1..15`; it affects Colossus state but does not override the active time limiter by itself.
- `$B465`: game mode. Default is `2`; `5` is correspondence mode and can run without returning inside a usual limit of cycles.
- `$B466/$B467`: mode and time-control values of the menu. Changing them did not alter the time of the first move in the tested path.
- `$B469/$B46E`: normal-mode move-time bytes. `02` produced about one C64 minute on `e2e4`; `0A` produced about five C64 minutes. `$B468/$B46A/$B46F` are kept at `0` then.
- What the menu itself writes (Shift-T, average mode; found on 2026-12-25): `$B468/$B469/$B46A` seconds, minutes and hours for the first 60 moves, `$B46B/$B46C/$B46D` for each later 60, `$B46E/$B46F` minutes and hours. 180 s a move is 3 in `$B46A`, `$B46D` and `$B46F`, 0 in the others. Setting only `$B469/$B46E` leaves 10 s a move after move 60.
- `$B417`: the cursor's square, 10 * rank + file. `$B327` on: the game's board as drawn, right during prediction too (`tools/match/colossus.py`).
- `$B49B`: prediction enabled flag. Default is `1`; set to `0` for engine-vs-engine matches. If left enabled, Colossus may display `Assumed:` and start calculating against its predicted opponent move instead of the move our engine actually supplied.

## Board/Move State Notes

Colossus uses a mailbox-style board at `$A700` while it is thinking after an
entered move, but this is not a reliable authoritative game board after
Colossus has replied. It can retain search/current-line state. Do not infer
completed Colossus replies from `$A700` alone.

- `origin = 13`
- `stride = 10`
- `address = $A700 + 13 + (8 - rank) * 10 + file`

Piece encoding:

- `00`: empty
- `01`: offboard border
- black: `02 p`, `03 n`, `04 b`, `05 r`, `06 q`, `07 k`
- white: `FE P`, `FD N`, `FC B`, `FB R`, `FA Q`, `F9 K`

When moves are poked into the KERNAL's key buffer, `$B49B` must be `0`, which switches
prediction off, as `tools/match/colossus.py` does. With prediction on, Colossus may display `Assumed:` and calculate against a
guessed opponent move, which desynchronizes automation.

Prediction works with a keyboard: while Colossus thinks it uses the KERNAL's key buffer as scratch and polls the matrix at `$DC01`. `tools/match/keycolossus.c` adds the matrix to fastcolossus, and `colossus:strongest` in `tools/match/engines.py` plays with prediction on.

With the book off, `1. e4 f6 2. Nc3` is a line in which Colossus may never commit a reply, even after billions of cycles.
