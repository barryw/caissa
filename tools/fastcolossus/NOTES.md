# fastcolossus: Colossus Chess 4.0 in a fast simulator

`fastcolossus.c` adds to `../fast6502_bridge/cpu6502.c` what Colossus needs of a C64: ROM and I/O banking by `$01`, the timers of CIA 1 with the interrupt 60 times a second, and the raster. It starts from two memory snapshots, `ready.ram.bin` and `ready_cpu.ram.bin` in `build/colossus_extract/runtime/`; `docs/colossus.md` says how to make them. In `server` mode a match runner drives it over a line protocol (`tools/match_fast.py`).

**Checked against VICE**: `vice_diff.py` steps both from the same snapshot, and program counter and registers were the same for at least 6,000 instructions (2026-06-17). `1. e4` is answered with `e7e5`, as in VICE.

VICE's monitor has to write `$00/$01` under `bank cpu`. Under `bank ram` the write reaches only the RAM below the port, and the banking stays as it was after the reset.

    make -C core build                              # also makes tools/fastcolossus/fastcolossus
    tools/fastcolossus/fastcolossus [max_cycles]    # from the repository root: the paths of the snapshots are relative
    FCDEBUG=1 FCFINE=1 tools/fastcolossus/fastcolossus 2000000      # every step
