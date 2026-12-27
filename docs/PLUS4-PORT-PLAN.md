# Caïssa on the Commodore Plus/4

Port plan for the 64 KB PAL and NTSC machines · 27 December 2026  
[Source reviewed at 76b7784](https://github.com/barryw/caissa/tree/76b7784336567b7facac0497e78af8fe5e363273) · Proposed work, untested on Plus/4

## Decision

Ship one chess engine and two small host programs. The first Plus/4 milestone is the existing C64 core answering a chess question on a Plus/4. Require byte equality of the **input image** across the two default packages. The image modifies itself in RAM, so compare packaged bytes before execution. A future machine needing different addresses can link the same source at a different placement.

Start with the 64 KB Plus/4, no book and the full 4 KB transposition table. A stock 16 KB C16 cannot hold even the 28 KB minimum. Defer the expanded C16, CMOS instructions, tournament clocks and layout generalization until they have their own tests.

## Ownership and interfaces

| Area | Owner and contract |
|---|---|
| Chess | Keep `src/`, `model/`, tuning data and rules tests shared. No machine names or hardware branches in move generation, search, evaluation or game rules. Keep the existing command and event ABI. |
| Build | Reuse `make image headers` and the generated assembly bindings. The first Plus/4 host can use ACME and include the existing binary. Use the same LLVM-MOS toolchain for the engine as today. No Plus/4 C runtime is needed to prove compatibility. |
| Game presentation | Leave `examples/chess/chess.c` working. Extract the command loop, level choices, input state and event-to-display logic only as the second host needs them. Share test transcripts and board layout data even if hosts use different languages. |
| Machine | Put Plus/4 startup, bank switching, TED, input, timer and packaging under `platforms/plus4/`. Retain the C64 entry point and existing targets. Use direct routines or link-time binding for machine services. Keep the search tick in assembly. |
| Tests | One set of positions, expected results and game transcripts. Machine-specific drivers load the PRG, inject keys, inspect output, and measure time. |

Use the existing `new_game`, `from_fen`, `hint`, `play`, `go`, `back` and `write_text` calls. No new engine API is needed. Host functions should deal in board squares, piece IDs, normalized input actions and elapsed time. VIC-II or TED register values belong only in the machine implementation.

## First memory map

These are proposed allocations. Check the linked map, load range, active bank and actual addresses accessed before treating this as a supported target.

| Inclusive addresses | Bytes | Purpose |
|---|---:|---|
| $0002–$005A | 89 | Borrowed by the core during calls. Keep IRQs and ticks out of it. Confirm restoration after every call. |
| $0100–$01FF | 256 | CPU stack shared with host. Budget 48 bytes for engine plus host, event, IRQ and nesting costs. Measure high-water mark. |
| $0800–$0BFF | 1,024 | TED attributes |
| $0C00–$0FFF | 1,024 | Default screen |
| $1001–$1FFF | 4,095 | BASIC launch stub, bank trampoline, first test driver and result mailbox. Fail the build on overflow. |
| $2000–$7FFF | 24,576 | Default writable core.bin including tables and interface |
| $8000–$8FFF | 4,096 | WORK under BASIC ROM |
| $9000–$9FFF | 4,096 | TT under BASIC ROM |
| $A000–$BFFF | 8,192 | Reserved for host expansion with RAM visible. Keep bank switching code below $8000. |
| $C000–$C7CF | 2,000 | Optional move log of 1,000 two-byte records under ROM. Initialize after banking. |

Leave all other regions alone except explicitly managed vectors and TED registers. No need to load a PRG through ROM for the first test. Place a stub and the core through $7FFF, then initialize writable storage in RAM. Confirm the loader does not place BASIC variables over the program. Treat the layout above as an ownership map, not a list of ranges to clear.

The default placement fits the existing linker. Its C64 checks cannot detect Plus/4 ROM overlays. Add a packaging check for CPU-visible RAM, bank state, overlap, stack, zero page and device windows. Check ignored reads described in INTEGRATION.md, including $B7A0, against the target map. Delay changes to `src/link.ld`, `tools/place.py` and the on-machine relocator until a target really needs a new placement. Keep all validators consistent when that happens.

## Implementation sequence

### PR 1 — Prove one binary works

1. Pin the compiler and baseline revision. Build the existing engine once from a clean checkout and save the image hash and test results. Use the current command below. The new host targets in later steps are proposals.

   ```sh
   make image headers IMAGE=build/6502 BASE=0x2000 WORK=0x8000 TT=0x9000 TT_KB=4 ZP=0x02 BOOK=0
   ```

2. Add `platforms/plus4/smoke.a` and `make smoke-plus4`. Package a $1001 PRG with generated bindings and the exact core bytes at $2000. Verify the CAISSA signature and ABI version. Run in VICE xplus4, explicitly selecting a 64 KB Plus/4.
3. From a known ROM-visible launch state, save processor status, mask IRQs, select RAM by writing $FF3F, initialize the parameter block, clear hook, callback, book, node and time limits, and set depth 2. Call new_game and hint. Save status, move, score, completed depth and node count to a low-RAM mailbox. Restore ROM via $FF3E **before** restoring the saved interrupt state. Return to the host on every failure path. Use this short IRQ-masked path only for bring-up.
4. Run the same position with identical limits and cold tables on the existing simulator. Compare the decoded result and ensure hint left the game unchanged. Check sentinel bytes, stack bounds, ZP restoration and return to BASIC. Repeat the test with a forced mate and a capture sequence that exercises LAX and SBX. Confirm actual opcode execution with traces.

**Exit** — The same core bytes produce identical deterministic results on both targets. If they diverge, compare the first differing instruction, bank state, effective address and flags before changing search code.

### PR 2 — Make searches interruptible

Use a dedicated RAM-visible play state. Keep a known entry and exit below $8000, preserve the RAM IRQ vector before replacing it, service only owned TED interrupts and restore the machine's vectors, bank, keyboard and timer configuration on exit. Never call a hidden KERNAL routine. If the host cannot safely restore a state, narrow the launch contract and test it.

Start with a TED raster interrupt once per frame and a host-owned monotonic counter outside the borrowed zero page. Normalize PAL and NTSC timing using measured frame rates with fractional accumulation. Read multi-byte time atomically. Use elapsed-time subtraction that survives wrap. Validate the IRQ path with display on and off. Do not count instructions as seconds. Do not copy the C64 jiffy addresses or assume its KERNAL clock runs with ROM out.

The IRQ preserves registers and flags, updates time and records input requests. The TICK path only reads host state and returns the existing stop signal. Keep drawing, formatting and KERNAL calls out of the tick. For timed searches use the existing hook with host limits, then retain a depth-limited mode for deterministic checks. If the engine's jiffy limit is used instead, supply time in the ABI's X/Y format.

**Exit** — Run 1, 15 and 120 second levels on both standards against independent emulator elapsed time, including counter wrap. Proposed tolerance is 1% plus one frame and the measured polling and search shutdown latency. Verify SPACE, cancel and exit during a deep search with IRQs firing. Confirm that IRQs cause no search drift at fixed depth.

### PR 3 — Play a complete game

Start with letters in TED text mode. Use the existing C64 game as the behavior reference. Implement move entry, promotion, illegal-move feedback, side selection, hint, undo, level selection, resign and new game. Normalize keys to actions. Make the keyboard routines work in the actual bank state. Keep the move log accessible whenever the engine can touch it. Use the existing event ABI to redraw the model after a move or undo.

Test castling, en passant, promotion and underpromotion, checkmate, stalemate, repetition, fifty-move claims, insufficient material, log exhaustion and invalid input. Compare resulting positions and statuses across hosts. Add graphical pieces only after the text board is playable.

If a common C host is useful, verify compiler calling convention, struct offsets, ZP and stack first. The existing C header was tested with LLVM-MOS. cc65 has a Plus/4 target, but its default zero-page allocation overlaps the engine. Put compiler-specific calls behind a small assembly bridge and never run compiled C inside TICK. Avoid a separate copy of the C64 game loop.

### PR 4 — Release and keep the targets together

- Add `make game-plus4`, `make test-plus4` and `make release-plus4` with separate host output directories. Preserve `make game` and the C64 archive contents. Emit a manifest with core hash, commit, ABI, CPU profile, placement, table size and book selection.
- Run existing `make test`, `make test-exact`, `make test-place` and `make test-game` on their supported configurations. Add a small xplus4 PR suite and a longer PAL/NTSC release run. Make a missing emulator or ROM an explicit skipped check locally and a release blocker in the Plus/4 job.
- Require byte equality only for matching core profiles. For alternative placements, compare identical positions at fixed depth or nodes with the same table state. Timed moves may differ. Benchmark Plus/4 throughput with the display on and off and report measured rates separately from C64 ratings.
- Publish standalone PRG and D64 artifacts, control reference, launch instructions and tested configurations. Request a stock Plus/4 hardware run before claiming real-hardware validation. Keep the C64 release independent.

## What the next port inherits

A new NMOS target supplies an address map, launch code, input, display, a time source and a test driver. If the target cannot execute LAX or SBX, add shared CPU-specific macros and a documented-opcodes build, then prove flag and move equivalence against the C model. Keep CPU options independent of machine names. Do not start a second search implementation.

## References

- [Engine integration and placement](https://github.com/barryw/caissa/blob/76b7784336567b7facac0497e78af8fe5e363273/docs/INTEGRATION.md), [command ABI](https://github.com/barryw/caissa/blob/76b7784336567b7facac0497e78af8fe5e363273/docs/API.md), [build rules](https://github.com/barryw/caissa/blob/76b7784336567b7facac0497e78af8fe5e363273/Makefile)
- [C64 host](https://github.com/barryw/caissa/blob/76b7784336567b7facac0497e78af8fe5e363273/examples/chess/chess.c), [linker constraints](https://github.com/barryw/caissa/blob/76b7784336567b7facac0497e78af8fe5e363273/src/link.ld)
- [Plus/4 memory map](https://www.c64-wiki.com/wiki/Commodore_Plus/4), [TED registers](https://plus4world.com/plus4encyclopedia/500024), [cc65 Plus/4 linker configuration](https://github.com/cc65/cc65/blob/master/cfg/plus4.cfg)
