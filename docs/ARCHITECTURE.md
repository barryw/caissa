# Architecture

Caïssa is **one chess engine**, written in portable C, that runs on the host and
compiles down to the 6502 for both Commodore 64 and Nova via llvm-mos, with
hand-written 6502 assembly for the hot paths. This document is the canonical map of what lives
where and how the pieces fit. (Until mid-2026 the repo carried a second,
hand-written ca65 engine in `src/`; it was removed and the C engine — formerly
`native/` — became the sole `src/`.)

## The engine (`src/`)
- `board.c` / `board.h` — 0x88 board, FEN, make/unmake, Zobrist hashing, the
  incremental material+PST accumulators.
- `movegen.c` / `movegen.h` — 0x88 pseudo/legal move generation + attack detection.
- `eval.c` / `eval.h` — full positional evaluation (40+ tunable weights in `g_w`),
  Texel-tuned, **bit-exact to `test/texel_eval.py`** (the python oracle).
- `search_core.inc` / `search.h` with `search_fullwidth.c` and
  `search_selective.c` plugins — iterative alpha-beta + quiescence, ordering,
  null-move, LMR, deadline control, deterministic opening book, and root safety.
- `*_6502.s` — hand-written 6502 assembly replacements for the hottest functions
  (`is_square_attacked`, `gen_pseudo`, `gen_legal`, `make_move`, `unmake_move`,
  and the monolithic `eval_full`). Each is gated by a `-DCREF_ASM_*` macro: the
  host build uses the C body (the oracle); the 6502 builds define the macro,
  `#ifdef` out the C, and link the asm. The asm is proven **bit-identical** to the
  C by the gate (move-for-move == host, eval 22157/22157).

## Public engine↔UI API (`src/caissa.h` / `src/caissa.c`)
The single header a UI uses to run a whole game: `caissa_new_game`, `caissa_state`
(mate/stalemate/draw classification), `caissa_legal_moves`, `caissa_bestmove`,
`caissa_commit`/`caissa_undo` (committed-game flow with 50-move/threefold/
insufficient-material + take-back), and `caissa_ponder`/`caissa_ponder_hit`. A thin
facade over the engine — the UI never touches internals. Full reference: `docs/API.md`;
test: `test/test_api.c`. Cross-toolchain target adapters live under `apps/c64/`
and `apps/nova/`; neither target owns a private copy of chess logic.

## Target boundary

The portable `src/` code is the source of truth. A target is allowed to provide
only these platform concerns:

- its UI-facing adapter and fixed-address call surface;
- its linker/memory profile and off-address-space storage accessors;
- hand-written implementations selected by the existing `CREF_ASM_*` gates.

The C64 target is the proven flat 64K profile: `make c64` produces `chess.prg`.
It ships the selective plugin, omits the low-value tiny TT, overlays the 103-entry
book with runtime search scratch, and supports iterative search through depth 6.
The root is full-width and independently rejects avoidable mate-in-one and
immediate major/minor hangs.

The Nova target is built by `make nova`. Its llvm-mos image has engine BSS at
`$2000-$366F`, low code/data at `$3670-$9FFF` (fixed ABI at `$4000`), and a 16 KiB extension image that
NovaChess pages into bank 1 at `$C000-$FFFF`. It reserves a contiguous 40 KiB,
4096-entry exact TT through Nova's allocator-managed XRAM page bitmap; search continues
without a TT if that reservation is unavailable. Low-RAM stubs switch ROM banks
around every extension call and leave Nova's primary runtime bank restored.
Because the image owns its startup rather than linking crt0, the boot stub also
initializes llvm-mos RS0 from `__stack` before recursive search enters C.

Nova publishes two ABI-compatible images: full search (`CHESSENG`) and rules-only
(`CHESSRUL`) for paths where a remote player supplies moves. Each has a normal
`.LOW` PRG and raw `.BANK` payload; the combined `.BIN` is retained for layout
auditing. `test/test_nova_abi.c` validates the adapter on the host, while the
NovaChess Makefile derives addresses from both linker maps and rejects any ABI
drift before packing the NDI.

Both adapters select wall-clock effort, not intentionally reduced move quality:
Easy/Medium/Hard/Expert are 5/15/45/120 seconds and interrupted iterations are
discarded. Nova runs full-width and always completes depth 2 before honoring the
deadline; C64 uses its explicit tactical root guard. Both use the same verified
repertoire and shared legality/evaluation.

## Front-ends (`apps/`)
- `apps/cli/cref.c` — host CLI: `cref bestmove "FEN" [depth]`, `cref selfplay`
  (reference-vs-reference A/B with per-side eval-weight overrides). The dev driver,
  eval oracle, and Stockfish measuring stick. Built to `build/cref`.
- `apps/c64/c64chess.c` — the playable C64 game (text UI over KERNAL stdio) →
  `chess.prg` via `tools/build_c64.sh`. Same engine, depth-limited for 1MHz.
- `apps/c64/caissa_abi.c` — fixed-address ABI blob so an external pure-asm host
  can embed and call the engine across toolchains.
- `apps/c64/caissa_server.c` — a **persistent** headless C64 bestmove server
  (`tools/build_caissa_server.sh` → `build/caissa_server.prg`): boots once, then
  loops serving one move per request over a pure-RAM handshake. Driven inside
  headless VICE by `tools/vice_caissa.py` for Caïssa-vs-Colossus matches.
- `apps/nova/caissa_nova.c` — adapter preserving NovaChess's Board88/move-list
  contract while translating calls into the shared board, game-state, and search
  functions. It is built in full-search and rules-only forms.
- `apps/nova/nova_abi_6502.s` / `nova_bank1_6502.s` — stable low jump table,
  IRQ-safe bank calls, engine-bank loader, and Nova XRAM TT reservation/access.
- `apps/nova/link.ld` — asserts the Nova BSS, low-image, and bank-1 boundaries.

## Tests + oracle (`test/`)
- `test_perft.c` / `test_eval.c` — host unit tests (built to `build/`).
- `texel_eval.py` — the python evaluation **oracle**; `eval.c` is held bit-exact to it.
- `native_perft_check.py` / `native_eval_check.py` — run the host binaries vs the
  oracle (`make verify`). `eval_corpus_check.py` — runs the 6502-compiled eval over
  the 22k corpus and diffs vs the oracle.

## Build + measurement (`tools/`)
- `tools/build_c64.sh` — build the C64 `chess.prg` (llvm-mos `mos-c64-clang` + asm).
- `tools/llvmmos_bench/` — the 6502 build + fidelity/speed rig:
  - `build_caissa.sh` — compile the C engine to a mos-sim 6502 image
    (`caissa.sim`) with the asm hot paths; validate move-for-move vs the
    matched-config host oracle (`/tmp/cref_mos`).
  - `speed_gate.sh` (`make gate`) — the regression gate: PERFT EXACT, eval
    22157/22157, golden search moves, 6502 image == host, and reports cyc/move.
  - `validate.c` / `eval_validate.c` — host runners that drive the 6502 image
    (FEN→move / FEN→eval) inside the cycle-exact core.
- `tools/fast6502_bridge/cpu6502.c` — the cycle-exact 6502 CPU core shared by all
  the host-side 6502 runners.
- `tools/build_nova.sh` — builds the full/rules Nova images and publishes each
  low PRG plus raw extension-bank slice for NovaChess packaging.
- Colossus match harness — plays Caïssa vs the real Colossus 4.0, both inside
  separate **headless VICE** x64sc cores (accurate by construction; built from
  `~/Git/vice-macos`, `--enable-headlessui`). `tools/match_caissa_colossus.py`
  is the game loop; `tools/vice_caissa.py` drives Caïssa's `caissa_server.prg`
  (RAM poke/peek, monitor 6511); `tools/vice_colossus.py` drives Colossus
  (screen-scrape, monitor 6510). See `docs/colossus.md` and `docs/HANDOFF.md`.
- Tuning/research — `texel_tune.py`, `term_tune.py`, `run_reference_match.py`
  (python reference-engine A/B), `native_vs_stockfish.py` (host vs Stockfish Elo).

## Data (`data/`)
Static assets: `opening_repertoire.json` (book source), opening suites
(`openings_big.txt`, `selfplay_openings.txt`, `stockfish_opening_fens.txt`), and
strength corpora.

## Build outputs (`build/`)
Host binaries (`cref`, `cref_mos`, `test_*`) plus generated data. **Also holds
irreplaceable assets** (`build/colossus_extract/` — the extracted Colossus runtime).
**Never `rm -rf build/`**; `make clean` only removes the specific binaries.

## Strength + the frontier

The stock-C64 selective profile now averages 4.33M/10.81M/29.99M/62.61M cycles
for completed depths 1–4 over the 50-position corpus. Its measured short-match
strength rises from roughly 1140 at depth 1 to 1350 at depth 4. Nova deliberately
keeps full-width search and uses its 12 MHz clock plus XRAM TT. The remaining C64
gap to Colossus is chiefly per-node cost and search efficiency, not divergent
rules or evaluation code.
