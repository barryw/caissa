# Caïssa

A chess engine for the Commodore 64 and Nova/NovaChess. It is **one engine**:
portable C that runs on the host (development, eval oracle, measuring stick) and
compiles down to the 6502 with **llvm-mos**, with hand-written 6502 assembly for
the hot paths. The same C ships in both products.

> Historical note: this repo used to carry **two** engines (a hand-written ca65
> asm engine in `src/` and a C engine in `native/`). They were converged in 2026:
> the C engine is now the sole `src/`; the old ca65 engine was removed. If you see
> stale references to `native/` or `engine_harness`, they predate the merge.

## Layout
| Path | What |
|---|---|
| `src/` | **THE engine** — `board/movegen/eval/search` (C) + 6502 hand-asm hot-path overrides (`*_6502.s`, incl. the monolithic `eval_full_6502.s`), gated by `-DCREF_ASM_*` |
| `apps/cli/` | `cref` host CLI — `bestmove`, `selfplay` (reference-vs-reference A/B) |
| `apps/c64/` | the playable C64 game (`c64chess.c` → `chess.prg`) + `caissa_abi.c` (ABI blob for embedding) |
| `apps/nova/` | NovaChess adapter + fixed assembly ABI, XRAM TT access, and low/banked linker layout |
| `test/` | host unit tests (`test_perft`, `test_eval`) + the python eval oracle (`texel_eval.py`) + bit-exact checkers |
| `tools/` | build scripts, the cycle-exact 6502 sim (`fast6502_bridge/cpu6502.c`), the speed gate, and the Colossus/Stockfish measurement harnesses |
| `data/` | static assets: opening repertoire, opening suites, texel/strength corpora |
| `docs/` | architecture (`ARCHITECTURE.md`) + campaign notes |
| `build/` | build outputs **and irreplaceable assets** (`build/colossus_extract`) — never `rm -rf build/` |

## Build & test
```sh
make            # build/cref  (host engine CLI)
make verify     # perft vs python-chess + eval bit-exact vs texel_eval (22157/22157)
make c64        # the playable chess.prg (llvm-mos + 6502 hand-asm); run: x64sc chess.prg
make nova       # NovaChess full/rules images, each split into .LOW + .BANK payloads
make gate       # full 6502 gate: fidelity (6502 moves == host) + speed (cyc/move)
```
Quick play: `build/cref bestmove "FEN" [depth]`.

## How it works
- **One C engine** (`src/`): 0x88 board, alpha-beta + quiescence search (transposition
  table, killers, null-move, LMR), and a Texel-tuned evaluation that is **bit-exact**
  to the python oracle (`test/texel_eval.py`), verified over a 22,157-position corpus.
- **6502 / C64**: compiled via llvm-mos; the hottest functions have hand-written 6502
  asm replacements (`src/*_6502.s`), gated by `-DCREF_ASM_*` and proven **bit-identical**
  to the C by the gate (move-for-move == the host engine).

## C64 and Nova targets

Both products compile the same `src/` engine. Target profiles change only the
adapter, link layout, and memory-backed search limits:

| Target | Build | Engine layout | Search storage |
|---|---|---|---|
| C64 | `make c64` | normal flat C64 PRG (`chess.prg`) | selective root-full search, compact verified book + tactical floor, no TT; iterative depth up to 6 |
| Nova / NovaChess | `make nova` | 27,024-byte low payload at `$3670-$9FFF` (ABI at `$4000`) plus 16 KiB bank at `$C000-$FFFF` | full-width search; 4096-entry/40 KiB exact TT in Nova XRAM; mandatory depth-2 floor |

`make nova` emits combined layout-audit images plus transport slices:
`build/CHESSENG.{BIN,LOW,BANK}` for full search and
`build/CHESSRUL.{BIN,LOW,BANK}` for rules-only/network play. NovaChess's build
copies the slices into its NDI, derives all shared addresses from the llvm-mos
map, and checks that the full and rules-only ABIs are identical. Arty hosts
stream the bank directly into extension ROM; NovaVM and ULX3S retain the
XRAM-plus-page-DMA fallback. The loader validates a bank signature before
dispatch, so an incompatible host fails visibly instead of starting with a
zeroed board. To build the consumer from a sibling checkout:

```sh
make -C ../NovaVM/software/examples/novachess ndi CAISSA_ROOT="$PWD"
```

The fixed Nova contract is in `apps/nova/`; NovaChess never links or maintains a
second chess implementation. Engine improvements in `src/` therefore ship to
both C64 and Nova, subject to both target gates.

Both targets expose the same effort model: Easy 5 s, Medium 15 s, Hard 45 s,
and Expert 120 s (the C64 UI also accepts a custom deadline). Levels never add
randomness or choose a known inferior move. Iterative deepening returns only the
last completed iteration. A 219-position verified source repertoire generates a
103-position ply-8 target book, making the first four moves per side immediate;
every C64 move also passes a mate-in-one/major-piece root guard, while Nova
always completes a full depth-2 search before honoring its deadline.

## Engine ↔ UI API
A chess UI drives the engine through one header, **`src/caissa.h`** — set up a
position, query state + legal moves, ask for a move, commit real moves (with
50-move / threefold / insufficient-material rules tracked), take back, and ponder.
Full reference + examples in **`docs/API.md`**; working example in `test/test_api.c`
(`make verify` runs it). A cross-toolchain / non-C UI can embed the fixed-address
blob in `apps/c64/caissa_abi.c`.

## Strength and speed — measured

The shipping C64 profile is deliberately selective, so old full-width depth/Elo
claims do not apply to it. The current cycle-exact 50-position average is:

| Completed depth | cycles/move | stock 1 MHz |
|---:|---:|---:|
| 1 | 4.33M | 4.3 s |
| 2 | 10.81M | 10.8 s |
| 3 | 29.99M | 30.0 s |
| 4 | 62.61M | 62.6 s |
| 5 | 153.89M | 154 s |

That is a 62% reduction at depth 4 from the prior 164.5M full-width baseline;
depth 3—the useful stock-C64 iteration—is now 30.0M, close to Colossus's roughly
20M-cycle default move. The deadline may spend the remaining budget attempting
the next iteration, which is discarded if incomplete.

A 100-game-per-depth calibration against Stockfish 18 measured approximately
1140 at depth 1, 1330 at depth 2, 1340 at depth 3, and 1350 at depth 4. Those short runs have wide
confidence intervals; they establish the current floor, not a marketing ceiling.
The stronger historic ~1800 result was a different full-width depth-6 profile.
Current release claims must use the shipping selective binary (`cref_mos`).

See `docs/performance.md` for the full speed/clock benchmark and
`docs/eval-rewrite-conclusion-and-goal-reframe.md` for why eval is tapped and speed
is the lever.

## Measurement harness
The 6502 build + cycle-exact fidelity/speed gate live in `tools/llvmmos_bench/`
(`build_caissa.sh`, `speed_gate.sh`, the `validate` FEN→move runner, the `caissa_prof`
profiler). Strength + clock benchmarks: `tools/onchip_strength_vs_tc.py`. A headless-VICE
Colossus 4.0 match harness (`docs/colossus.md`) plays the real Colossus against the engine.

See `docs/ARCHITECTURE.md` for the full picture and `docs/performance.md` for the speed campaign.
