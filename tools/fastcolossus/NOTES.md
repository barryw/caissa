# fastcolossus: Colossus Chess 4.0 in a fast simulator

`fastcolossus.c` adds to `../fast6502_bridge/cpu6502.c` what Colossus needs of a C64: ROM and I/O banking by `$01`, the timers of CIA 1 with the interrupt 60 times a second, and the raster. It starts from two memory snapshots, `ready.ram.bin` and `ready_cpu.ram.bin` in `build/colossus_extract/runtime/`; `docs/colossus.md` says how to make them. A match runner drives it over a line protocol (`tools/match_fast.py`). `make -C core build` makes it.

**Checked against VICE** on 2026-06-17: stepped from the same snapshot, program counter and registers were the same for at least 6,000 instructions. `1. e4` is answered with `e7e5`, as in VICE. The tool for that, `vice_diff.py`, went after commit `b89fa4a`.
