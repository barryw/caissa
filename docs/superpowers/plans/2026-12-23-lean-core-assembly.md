# Lean Core: 6502 Assembly and Embedding Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn the gated C prototype into a 6502 engine that plays the same moves, beats Colossus 4.0 at equal time with at least 65%, and embeds in other C64 programs.

**Architecture:** Hand-written assembly in `core/6502/` mirrors `core/model/` routine by routine. A host tool runs every assembly routine beside the model's in the model's own searches, compares state and counts cycles. The finished core is one relocatable image with a jump table; the match rig and the example host both use only that jump table.

**Tech Stack:** llvm-mos assembler and linker (`~/Git/llvm-mos/build/bin`), C99 host tools on `tools/fast6502_bridge/cpu6502.c`, Python 3 with python-chess, `/usr/local/bin/x64sc` for the final check.

**Spec:** `docs/superpowers/specs/2026-12-22-lean-c64-core-design.md`, stages 3 (Tasks 1 to 5), 4 (Tasks 6 to 11) and 5 (Tasks 12 to 15). The gated engine is commit `b8727d5`: 74.75% (68.3 to 80.3) over 200 games at 1,750 nodes.

## Global Constraints

- No code, tables, weights, or opening lines copied from any other engine or from this repo's `src/`. Colossus is not disassembled. Weights and book come only from this engine's self-play; Stockfish may filter openings and grade moves in reports.
- `src/` and the Nova build stay untouched. New code is under `core/`. Branch `lean-core`.
- The model is the reference. The assembly returns its move, score and node count exactly. A change of behaviour is made in the model first, tested there, then ported.
- Memory: code and fixed tables 14 KB, evaluation data 8 KB, working memory 4 KB, transposition table 4 KB, book 2 KB, 32 KB in all; one contiguous zero-page range of at most 96 bytes.
- Speed first (user, 2026-12-23: "use every single trick you can think of to squeeze every cycle you can out of the 6510"). Besides documented opcodes, the stable undocumented NMOS ones are allowed: LAX (memory forms), SAX, DCP, ISC, SLO, RLA, SRE, RRA, SBX, ALR, ARR (D clear), ANC. The unstable ones are not: ANE/XAA, LAX immediate, SHA, SHX, SHY, TAS, LAS. The simulator's support for them is checked against VICE.
- Self-modifying code is allowed. Every patched byte is written again in the same host call before it is used, so WORK, TT and the parameter block still hold the whole game. The stack pointer is never used as a data pointer, because interrupts stay on.
- No recursion. No SEI. No access to `$D000-$FFFF`, no KERNAL or BASIC calls. The I flag is never changed, which meets the spec's 100-cycle limit with nothing to measure.
- Gates: at most 10,000 projected cycles per node; at least 50% at equal time; then at least 65% over 400 games. Never lowered. A failed gate stops the plan and brings the user the numbers.
- Equal time: hard limit of 14,000,000 cycles per move, and our match total may not exceed Colossus's total.
- Matches use at most 8 workers. `openings_final.txt` is played only in Task 11 Step 5.
- `make -C core test` stays near a minute: it takes 72 s now (reported), and all tests of this plan may add at most 15 s. Longer checks go into `make -C core test-exact`.
- The rules for reports hold: `core/RESULTS.md` gets every measurement and match that supports a decision.

## Review Focus

- A host callback written in C: compiled code uses zero page and may overwrite the engine's. Callbacks may clobber A, X, Y and flags, never the engine's range. Pinned in Tasks 9 and 15.
- A stop request that is already set when the search starts, or arrives before a legal root move is known: a legal move is still returned. Pinned in Task 9.
- Any call after a rejected FEN or before `init`: an error status, no hang, no write outside the engine's memory. Pinned in Task 9.
- The move log fills up, or take-back is called at the start of the game: play goes on, take-back reports an error, nothing is written past the log. Pinned in Task 12.
- The host calls with decimal mode set or interrupts disabled: correct results, and both flags as before on return. Pinned in Task 13.

## Memory map

Addresses are the default build; `BASE`, `WORK`, `TT` and `ZP` are build variables. The default ends below the BASIC ROM.

| Region | Default | Limit | Planned use | Source |
|---|---|---:|---:|---|
| Code and fixed tables | `$2000-$57FF` | 14,336 | 12,079 | mostly estimate, below |
| Evaluation data | `$5800-$77FF` | 8,192 | 7,472 | measured, below |
| Book | `$7800-$7FFF` | 2,048 | 2,047 | 2 + 409 x 5 |
| Working memory | `$8000-$8FFF` | 4,096 | 4,016 | derived, below |
| Transposition table | `$9000-$9FFF` | 4,096 | 4,096 | 512 x 8 |
| **Total** | 32 KB | **32,768** | **29,710** | |

**Evaluation data**, from the kernel built with the current weights: `WEIGHT` 6,144 + nine product tables of 128 = 1,152 + square rows 128 + page tables 32 = 7,456, and the hidden biases 16 that a reset needs. The reported 7,712 belongs to the weights before `304b3b7`, which needed eleven product tables.

**Code and fixed tables.** Measured: net8 kernel 1,414. Everything else but the hash keys is an estimate.

| Part | Bytes |
|---|---:|
| Jump table, header, parameter block | 128 |
| Hash keys (Task 1): 771 for pieces + 25 x 4 | 871 |
| Small tables: `JOINED` 256, castling 128, steps, values, margins | 480 |
| `eval.s`: kernel 1,414 and reset | 1,500 |
| `position.s`: make, unmake, null, commit, repetition | 1,500 |
| `attack.s`: attacks and legality 800; pseudo-legal and gives-check 500 | 1,300 |
| `moves.s`: generation | 900 |
| `exchange.s` | 750 |
| `search.s`, `table.s` | 2,900 |
| `bareking.s` | 300 |
| `api.s`, `fen.s` | 1,350 |
| `book.s` | 100 |
| **Total** | **12,079** |
| Reserve | 2,257 |

Size is a real risk: the same model code, compiled by llvm-mos with `-Os`, is 22,864 bytes with the net8 kernel in place of the C evaluation (measured, without tables or the API). Task 5 therefore projects size as well as cycles. Without Task 1 the hash keys take 3,172 bytes and the reserve disappears.

**Working memory**, offsets from `WORK`. Tables indexed in hot loops do not cross pages.

| Offset | Bytes | Content |
|---|---:|---|
| `$000` | 768 | history: 6 types x 128, same order as `refuted` |
| `$300` | 128 | board; the list slot of square `sq` is at `sq + 8`, in the off-board half |
| `$380` | 64 | `list_sq`, `list_piece`, both sides |
| `$3C0` | 26 | between calls: move number, log pointer, capacity, count, usable; limits, start time, best, score, depth |
| `$3DA` | 38 | start position for take-back: 32 packed board, side, castling, en passant, clock, move number |
| `$400` | 1,152 | move storage: 576 from bytes, then 576 to bytes |
| `$880` | 288 | undo: 9 arrays x 32 plies |
| `$9A0` | 928 | nodes: 11 word arrays (low 32, high 32) and 7 byte arrays |
| `$D40` | 96 | zero-page exchange area |
| `$DA0` | 528 | repetition history: 4 byte planes x (100 game + 32 search) |
| `$FB0` | 80 | free |

768 + 128 + 64 + 64 + 1,152 + 288 + 928 + 96 + 528 = 4,016. The model counts 4,052 because it has separate board and slot arrays and other evaluation padding; it lacks the exchange area, start position and log fields. The host owns the FEN text, the board to load and the move log. `legal` returns its list in the move storage. If more room is needed: pack the four flags `checked`, `raised`, `narrow`, `futile` into one byte per ply (96 bytes), then cut the move storage in model and assembly to 448 moves (256 bytes; at most 322 were used in 50,000 searches, reported).

**Zero page**, at most 96 bytes: accumulators 32; evaluation temporaries 5; hash 4; side, castling, en passant, clock, reversible, game history, ply and two piece counts 9; move in hand 6; storage pointers 8; history and table pointers 4; node count 4; dispatch pointer and poll state 3; scratch shared by attack, generation and exchange 16. Total 91.

## Cycle budget per node

Counts are **measured** for this plan: a scratch copy of the model at `b8727d5` with counters, the 200 positions of `core/6502/timing/positions.txt`, 1,750 nodes each.

| Per node | Count | Per node | Count |
|---|---:|---|---:|
| Makes (with a capture) | 0.957 (0.397) | Attack scans asked for by the model | 3.09 |
| Piece updates, evaluations | 4.640, 0.890 | of these `in_check` after a move | 0.97 |
| Capture and quiet generations | 0.539, 0.089 | legality tests, in check or king move | 1.12 |
| Board steps while generating | 24.8 | legality tests of one possible pin | 0.70 |
| Exchanges (settled by the values alone) | 0.643 (0.199) | gives-check tests | 0.30 |
| Table looks and stores | 0.52 | Passes through `next_move`'s loop | 4.26 |

| Budget line | Cycles | Source |
|---|---:|---|
| Make and unmake, without evaluation | 1,200 | target (spec); operation count suggests 900 |
| Generation, legality, `in_check` | 2,200 | target (spec); operation count suggests 2,140 |
| Evaluation: 4.640 x 329.1 + 0.890 x 328.3, and the bare-king test 10 | 1,830 | measured, but the 10 is estimated |
| Ordering: exchange 425, history 300, captures 55, killers 20 | 800 | estimate, `task-12a-report.md` |
| Pruning: gives check and repeats 250, windows, margins, counts 90 | 340 | estimate, same; its legality, evaluation and null-move items are in the lines above |
| Hash table and repetition | 500 | target (spec) |
| Control flow, polling included | 1,000 | target (spec) |
| **Total** | **7,870** | 130 under 8,000 |

The unwritten part at the pilot's end is 800 + 340 + 500 + 1,000 = **2,640**. The pilot's measured part may therefore cost at most 5,360 for a total of 8,000 and 7,360 for 10,000.

The biggest unknown is attack scans: at about 450 cycles each (estimate) the model's 3.09 per node cost 1,390. Two shortcuts give the same answers with fewer scans, and are part of the design: a non-king move out of check needs only the line from the king through its from square, and `in_check` after a legal move needs only the moved piece's attack on the king and the lines it opened. Task 2 measures this first, Task 3 measures generation, the second unknown.

**Speed-ups.** Tried in the task that writes the routine, not only when a gate is missed; each measured and kept only if it saves cycles within the size limit. Below 8,000 cycles, keep going: every cycle saved is more nodes.

1. A combined from/to network update for moves and unmoves: one pass that subtracts one row and adds the other. Suggested in Task 11 of the previous plan, never tried; about 380 cycles per node saved, 900 bytes (estimate).
2. Ray steps unrolled by direction in `attack.s` and `moves.s`.
3. Make and unmake with separate paths for quiet moves, captures and special moves.
4. Fewer nodes: the spec's rerun of the stage 2 match at `14,000,000 / projected` nodes.

## How assembly and model are compared

**Per routine: `shadow`.** The model runs its own search with its functions wrapped, as `run_timing.c` does. Each call also runs the assembly routine on the assembly's own memory; result and state are compared after every call, and a difference stops the run with routine, FEN and first wrong byte. Memory is filled with `$AA`, in a second run with `$55`, before the image is loaded, so a read of unset memory shows.

**Whole search: `core_sim`.** After each search it compares move, score, nodes, depth, the whole transposition table, `refuted` and `killer`. Searches follow each other without clearing, as in a game. A difference is narrowed by bisecting the node limit.

**Masked**, because the model leaves old data there (rulings of Tasks 4 and 7):

| Data | Compared |
|---|---|
| Board, slots | the 64 real squares; the model has no slot data in off-board bytes |
| Undo arrays | plies below `ply`; for a null move only castle, ep, halfmove, reversible; `undo_cap_slot` only where `undo_cap_sq` is a square |
| Repetition history | entries below `game_history + ply` |
| Node arrays | plies up to the current one; at the current ply not `move` and `narrow` until its first move is made |
| Move storage | from `start[ply]` to `end[ply]` of each live ply |
| Accumulators | as sums; the assembly splits them into signed low byte and high byte, as `net8.s` does |
| Exchange | the assembly answers only "loses nothing", so compare with `exchange_sign(...) >= 0` |

`list_piece` of captured pieces is live data and is compared. Table entries are 8 bytes in the model's order and compared whole, including the hash move kept by upper-bound entries. A mate that the model misses at the ply or storage limit with the clock at 100 must be missed by the assembly too: it returns 0 there.

## Settled design decisions

- **Hash keys overlap:** key *i* is bytes *i* to *i*+3 of one 771-byte string. It saves 2,301 bytes at no cycles, and in 5.9 million distinct positions gave 4,086 collisions of 32 bits against 4,028 expected (measured in scratch). It changes table indexes, so Task 1 checks strength.
- **Build-time configuration** (`BASE`, `WORK`, `TT`, `TT_KB`, `ZP`, `BOOK`): the spec asks for a binary built for a chosen address, and absolute addresses are fastest.
- **`TT_KB` is 0, 2 or 4:** below 256 entries the stored 24 bits no longer cover the hash; above 4 KB the 32 KB total is exceeded.
- **`WORK` and `TT` can be placed apart from the image:** `$C000-$CFFF` is free on a C64 and lets a host keep more room.
- **Zero page is exchanged, not copied out:** the area holds the engine's bytes between calls and the host's during them, so 96 bytes serve both.
- **The callback returns time and cancel together**, A nonzero to cancel and X/Y a 16-bit jiffy count: one call, and the engine needs no clock.
- **The engine writes the move log** into the host's buffer when a move is made: the host cannot get it wrong.
- **Polling at each node and every third pass of `next_move`'s loop:** one search passed it 71 times without a move (measured), too long for 50,000 cycles.
- **The cycle limit lives in the match driver**, which cancels 100,000 cycles early: 50,000 for the longest wait between polls and 50,000 to unwind 32 plies (estimate, tested in Task 9). The engine stays free of machine timing.
- **Match cycles include the 60 Hz interrupt:** Colossus's count includes its interrupt handler, so ours must too.
- **At the long level the new engine gets 52,000,000 cycles**, the median Colossus used there, as 14M is at the default level. The spec says about 60M; Colossus's mean is 59.8M.
- **New openings file `openings_asm.txt`:** only 200 tuning openings are unused by gate attempts, too few for the pilot rerun, the 50% gate, its repeats and the overfitting checks.

**Needs the user's choice:** nothing before the start. A failed gate comes back to the user as the spec says.

## Files

| Path | Responsibility |
|---|---|
| `core/6502/layout.inc` | all addresses of zero page, working memory, parameter block |
| `core/6502/{position,attack,moves,eval,exchange,table,bareking,search}.s` | the engine |
| `core/6502/{api,fen,book}.s` | jump table, zero-page exchange, host calls, book |
| `core/6502/gen_tables.c` | writes hash, evaluation and small tables as assembler source |
| `core/6502/sim/shadow.c` | per-routine comparison, cycles, projection |
| `core/6502/sim/core_sim.c` | runs the image through its jump table; line protocol |
| `core/6502/include/caissa_core.h` | header for llvm-mos C hosts |
| `core/6502/host/{example.c,example.bas}`, `core/6502/EMBEDDING.md` | example hosts, contract |
| `core/train/make_book.py`, `core/6502/book.bin` | book |
| `core/match/engines.py` | adds the `asm` engine |
| `core/test/{test_shadow,test_core,test_embed}.py`, `core/test/vice_check.py` | tests |

---

## Stage 3: assembly pilot

### Task 1: Model settings the 6502 needs

**Files:** Modify `core/model/gen_hash.c`, `core/model/search.c`, `core/Makefile`, `core/test/test_position.c`, `core/test/test_search.c`, `core/RESULTS.md`.

**Interfaces:**
- Produces: `HASH_PIECE` and the other tables in `hash_keys.h` as before, plus `HASH_BYTES[771]`; `HASH_PIECE[t][i]` is the little-endian word at `HASH_BYTES[128 * t + i]`. Compile-time `TT_ENTRIES` (0, 256, 512; default 512) and `STORAGE_MOVES` (default 576; at least 321). With `TT_ENTRIES` 0 nothing is found or stored.

- [ ] **Step 1: Write failing tests:** the overlap rule holds for all 768 keys; all 793 keys differ and none is 0; hashes of 1,000,000 distinct positions from seeded random games have at most 160 collisions (116 expected); `test_search` passes with `TT_ENTRIES` 0, 256 and 512, and with `STORAGE_MOVES=330` finds `search_no_room > 0` and still returns legal moves.
- [ ] **Step 2:** Run `make -C core test`. Expected: failure.
- [ ] **Step 3: Implement.** The 771 bytes come from the existing seeded generator, bits 13 to 20 of each output.
- [ ] **Step 4:** Run `make -C core test` and `make -C core test-san`. Expected: pass.
- [ ] **Step 5: Strength check.** Against the binary of `b8727d5`: 1,000 fixed games, `openings_selfplay.txt` offset 2000, count 500, 1,750 nodes each. Pass: the 95% interval reaches 50%. If not, keep the old keys, record it, and take the 2,301 bytes from the reserve.
- [ ] **Step 6:** Commit `feat(core): hash keys and table sizes that fit the 6502`.

### Task 2: Layout, shadow tool, attacks and legality

**Files:** Create `core/6502/layout.inc`, `core/6502/gen_tables.c`, `core/6502/attack.s`, `core/6502/sim/shadow.c`, `core/test/test_shadow.py`; modify `core/Makefile`.

**Interfaces:**
- Consumes: `cpu6502.h`; `core/6502/timing/run_timing.c` as the pattern for wrapping.
- Produces: `make -C core core-image` builds `core/build/6502/core.bin` and `core.sym` from `BASE`, `WORK`, `TT`, `TT_KB`, `ZP`, `BOOK`. `shadow IMAGE POSITIONS NODES` prints calls per node, cycles per call and cycles per node for each routine; exit 1 at the first difference. In C: `load_state(const Position *)`, `check_state(const Position *)`, applying the masks above.
- Routines, results in the carry (set = yes): `square_attacked` (X square, A attacking side as 0 or 8), `move_legal` (move in hand, `checked` flag), `in_check_after` (after a legal move was made), `in_check` (any position).

- [ ] **Step 1: Write failing tests:** `shadow` is clean on 40 positions at 200 nodes for every routine present; altering one byte of `JOINED` in the image makes it fail and name the routine; the link fails with a clear message when a region exceeds its limit, zero page exceeds 96 bytes, or a region touches `$A000-$BFFF` or `$D000-$FFFF`.
- [ ] **Step 2:** Run `python3 -m pytest core/test/test_shadow.py -q`. Expected: failure.
- [ ] **Step 3: Implement** the layout exactly as in the memory map, then the four routines with both shortcuts. En passant always takes the full scan.
- [ ] **Step 4:** Run the tests, then `shadow` on all of `positions.txt` at 1,750 nodes. Expected: no difference.
- [ ] **Step 5: Early warning.** Record the cycles per node of legality and `in_check` together. The budget expects about 940 (estimate). Above 1,400, apply fallback 2 to `attack.s` before Task 3.
- [ ] **Step 6:** Commit `feat(core): 6502 attacks and legality, checked against the model`.

### Task 3: Move generation

**Files:** Create `core/6502/moves.s`; modify `core/6502/sim/shadow.c`, `core/test/test_shadow.py`.

**Interfaces:** Produces `gen_captures` and `gen_quiets`: append to the move storage at the zero-page pointer `end` and advance it. Move order is the one `moves.h` defines.

- [ ] **Step 1: Write failing tests:** both lists equal the model's, in order, on the six perft positions, the position with 218 moves, and 40 positions at 200 nodes; nothing is written past `end`.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** Run, then `shadow` on all positions at 1,750 nodes. Expected: no difference. Record cycles per node; generation and Task 2 together are budgeted at 2,200.
- [ ] **Step 5:** Commit `feat(core): 6502 move generation`.

### Task 4: Make, unmake and evaluation

**Files:** Create `core/6502/position.s`, `core/6502/eval.s`; modify `core/6502/sim/shadow.c`, `core/test/test_shadow.py`.

**Interfaces:**
- Produces: `make`, `unmake`, `make_null`, `unmake_null`, `commit`, `is_repetition`, `eval_reset`, `evaluate_net` (score in A low, X high).
- `eval.s` starts from `core/6502/timing/net8.s`, which is this project's own work.

- [ ] **Step 1: Write failing tests:** state equals the model's after every make, unmake and null move in 40 positions at 200 nodes; 200 seeded random games of up to 300 half-moves by `commit` keep state and history equal, including more than 100 reversible moves in a row, castling on both sides, en passant and all four promotions; perft through the assembly routines alone gives the counts of `perft_expected.json` at depth 3; the fault injection of Task 2 with a weight of a pawn on e4.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** Unmake restores the hash from the history, as the model does.
- [ ] **Step 4:** Run, then `shadow` on all positions at 1,750 nodes. Expected: no difference; net8 within 2% of 329 cycles per update and 328 per evaluation.
- [ ] **Step 5:** Commit `feat(core): 6502 make, unmake and evaluation`.

### Task 5: Pilot gate

**Files:** Modify `core/6502/sim/shadow.c`, `core/RESULTS.md`; create `core/match/openings_asm.txt`; modify `core/test/test_openings.py`.

**Interfaces:** Produces `shadow --project`: measured cycles per node of all assembled routines, plus the budget lines of those not yet written (2,640 now), their sum, the node limit, code size, and projected code size = measured + estimate of the rest x (measured / estimate) of the parts written, both from the size table.

- [ ] **Step 1: Test** that `--project` equals the sum computed from its own per-routine output, and that a routine counted as written leaves the unwritten part.
- [ ] **Step 2:** Run `shadow --project` on `positions.txt` at 1,750 nodes, then at the node limit it prints, until the limit repeats.
- [ ] **Step 3: Decide.**

| Projected cycles per node | Do |
|---|---|
| 8,000 or less | continue |
| 8,001 to 10,000 | fallbacks 1 to 3, measure again; if still above 8,000, Step 4 |
| above 10,000 | fallbacks 1 to 3, measure again; if still above 10,000, stop and bring the user the numbers |

Projected size above 14,336: shrink first (loops for unrolled code outside the network kernel and ray steps), measure cycles again. If both limits cannot hold, stop and bring the user the numbers.

- [ ] **Step 4: Rerun, only if above 8,000.** The model at `floor(14,000,000 / projected)` nodes against `colossus`, `openings_tune.txt` offset 200, count 100. Gate: at least 60%. Below: stop and bring the user the numbers.
- [ ] **Step 5:** Generate the openings with `make_openings.py asm 400`; extend `test_openings.py` to the new file. Expected: pass; no final position shared with another set.
- [ ] **Step 6:** Record the table of measured, estimated and target figures in `RESULTS.md`. Commit `feat(core): assembly pilot passes its cycle gate`.

---

## Stage 4: full assembly core

After each of Tasks 6 to 8, run `shadow --project` again with the new measurements and apply Task 5 Step 3. A rerun of the match that passed at a node limit no higher than the new one need not be repeated.

### Task 6: Ordering

**Files:** Create `core/6502/exchange.s`; modify `core/6502/attack.s`, `core/6502/position.s`, `core/6502/sim/shadow.c`, `core/test/test_shadow.py`.

**Interfaces:** Produces `exchange_ok` (carry set when the move loses nothing), `move_pseudo_legal`, `is_quiet`, `quiet_gives_check`, `would_repeat`, `take_best_capture`, `find_best_quiet`, `add_history`, `halve_history`.

- [ ] **Step 1: Write failing tests:** each routine equals the model on 40 positions at 200 nodes; `exchange_ok` also on every capture of 2,000 seeded random positions, and `move_pseudo_legal` on 20,000 random move values, reserved bits included; ties in both selections resolve as in the model; an addition that overflows halves all 768 entries first.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** `exchange_ok` answers yes at once when the captured piece is worth at least the capturing one and nothing promotes.
- [ ] **Step 4:** Run, then all positions at 1,750 nodes. Expected: no difference. Ordering is budgeted at 800 cycles per node.
- [ ] **Step 5:** Commit `feat(core): 6502 move ordering`.

### Task 7: Table, bare kings and node limits

**Files:** Create `core/6502/table.s`, `core/6502/bareking.s`; modify `core/6502/sim/shadow.c`, `core/test/test_shadow.py`.

**Interfaces:** Produces `table_find` (carry set when found; X/Y entry address), `table_store`, `evaluate` (the search's own, with the bare-king term), `has_room`, `has_piece`, `fifty_out_of_reach`.

- [ ] **Step 1: Write failing tests:** the whole table equals the model's after every store, with mate scores of both signs, for `TT_KB` 0, 2 and 4; `evaluate` equals the model on 500 bare-king positions covering every branch of `can_mate`, both clamps by poked accumulators, and both sides to move; `has_room` equals the model for every start from 0 to 576 in the position with 218 moves.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** `has_room` is true at once while `start` is below 256: 576 - 321 = 255.
- [ ] **Step 4:** Run. Expected: pass.
- [ ] **Step 5:** Commit `feat(core): 6502 transposition table and bare-king evaluation`.

### Task 8: Search

**Files:** Create `core/6502/search.s`, `core/6502/sim/core_sim.c`, `core/test/test_core.py`; modify `core/Makefile` (target `test-exact`).

**Interfaces:**
- Consumes: everything above. Stage and bound codes are the model's.
- Produces: `search_run`, using limits and results at `$3C0` and the node count in zero page. `core_sim IMAGE` speaks the model's line protocol; `go` also accepts `cycles C`, and the answer ends with `cycles K`. `core_sim IMAGE --compare FILE NODES` runs the model beside it.

- [ ] **Step 1: Write failing tests:** exact on 60 positions at 200 nodes; at node limits 1, 2 and 3; at depth limits 1 to 3; across a 20-move game without clearing; with `TT_KB=0`; with `STORAGE_MOVES=330` in both; on a mate that falls on clock 100 at the storage limit, where both return 0; one altered margin byte is noticed.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement** as a loop over plies, like `iterate`. Only the features switched on in the model exist; there are no switches.
- [ ] **Step 4: Exact match, the spec's requirement.** `make -C core test-exact`: 1,200 positions, no difference in move, score, nodes, depth, table, history or killers. 1,000 are sampled from self-play games on `openings_selfplay.txt`, each after the player's previous search; 200 are directed: perft positions, 218 moves, bare kings, clocks from 68 to 100, near repetitions, promotions, both castlings, endless checks reaching ply 32. Limits: 1,750 nodes for the first 1,000; 1, 50, 300 and 5,000 for the others in turn. Run with both memory fills.
- [ ] **Step 5:** Measure the real cycles per node over the first 1,000 and replace the projection by it.
- [ ] **Step 6:** Commit `feat(core): 6502 search plays exactly like the model`.

### Task 9: Host calls for play

**Files:** Create `core/6502/api.s`, `core/6502/fen.s`; modify `core/6502/sim/core_sim.c`, `core/test/test_core.py`.

**Interfaces:** Produces the image's fixed front:

```
BASE+$00  JMP init        clear everything, start position
BASE+$03  JMP set_fen     from IN
BASE+$06  JMP set_board   from IN (Task 12)
BASE+$09  JMP make        MOVE; checks legality
BASE+$0C  JMP take_back   (Task 12)
BASE+$0F  JMP legal       (Task 12)
BASE+$12  JMP state       (Task 12)
BASE+$15  JMP search
BASE+$18  JMP stop        sets a flag; may be called from an interrupt or the callback
BASE+$20  "CAISSA" version, WORK, TT, TT pages, ZP, image length
BASE+$40  parameter block, 64 bytes, words low byte first
  +0 STATUS  +1 FLAGS (bit 0: use the book)  +2 IN  +4 MOVE  +6 JIFFIES  +8 NODES (4)
  +12 DEPTH  +13 CALLBACK  +15 LOG  +17 LOG_MAX (half-moves)  +19 BEST  +21 SCORE
  +23 NODES_DONE (4)  +27 DEPTH_DONE  +28 GAME_STATE  +29 COUNT  +30 LIST  +32 LOG_COUNT
```

STATUS: 0 done, 1 bad position, 2 illegal move, 3 no take-back, 4 no valid position, 5 no way to end the search. Limits of 0 mean none; `search` gives status 5 when JIFFIES is set without a callback, or when there is neither a limit nor a callback. `init` leaves IN, limits, callback and log fields alone.

- [ ] **Step 1: Write failing tests,** all through the jump table: exact play as in Task 8 Step 1; the FEN cases of `test_position.c`, accepted and rejected alike; zero page equal before and after every call; every call but `init`, `set_fen` and `stop` gives status 4 before `init` and after a bad FEN; node, depth and jiffy limits; stop already set, and stop at the first poll, return a legal move; a callback that clobbers A, X, Y and flags changes nothing; over the 200 positions and the position with 218 moves, at most 50,000 cycles between polls and at most 100,000 from cancel to return.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** Poll in `search_run` where the model calls `stop`, and every third pass of the `next_move` loop; until a legal root move is known a cancel is remembered, not obeyed. The stop flag is cleared when `search` returns, so a stop just before a search counts. Entry saves flags and does CLD; exit restores them.
- [ ] **Step 4:** Run, then `make -C core test-exact` through the jump table. Expected: pass.
- [ ] **Step 5:** Commit `feat(core): jump table, limits and polling`.

### Task 10: Equal-time match, 50% gate

**Files:** Modify `core/match/engines.py`, `core/6502/sim/core_sim.c`, `core/test/test_match.py`, `core/RESULTS.md`.

**Interfaces:** Engine spec `asm:IMAGE:CYCLES`, unit cycles. `core_sim` keeps the game: when a `position` line extends the last one it plays only the new moves, and their cycles are charged to the next `go`. A `go cycles C` that uses more than C is an error, which the runner counts as a crash.

- [ ] **Step 1: Write failing tests:** the reported cycles include make, search, entry and exit; no move of 20 games at 14,000,000 exceeds the limit; the same game gives the same cycles twice; a match whose A total exceeds B's total is reported as not at equal time when both units are cycles.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** Measure on a scratch copy of `fastcolossus.c` the mean cycles of one interrupt during Colossus's search; `core_sim` adds that many every 16,421 cycles and advances the jiffy count. Record the figure.
- [ ] **Step 4: Gate.** `asm:...:14000000` against `colossus`, `openings_tune.txt` offset 300, count 100. Pass: score at least 50%, no illegal move, crash or void run, our total at most Colossus's. Report interval, cycles and nodes per move of both sides.
- [ ] **Step 5: If below 50%:** compare the nodes reached with 1,750 and grade the 100 worst moves. Cut cycles by the fallbacks, or improve the model by the rules of the previous plan's Task 12 (one change, SPRT `[0, 10]`), port, and pass `test-exact`. Next attempts: `openings_asm.txt` offset 0, then 100. After the third failed attempt stop and bring the user the numbers.
- [ ] **Step 6:** Commit `feat(match): the 6502 core plays Colossus at equal time`.

### Task 11: Finish line

**Files:** Modify `core/RESULTS.md`.

- [ ] **Step 1:** Freeze the image: record commit and SHA-256. `make -C core test` and `test-exact` pass on it.
- [ ] **Step 2: Overfitting check, long time:** `asm:IMAGE:52000000` against `colossus:long`, `openings_asm.txt` offset 200, count 100. Pass: at least 50%, our total at most Colossus's.
- [ ] **Step 3: If the long level stalls** in more than 5% of openings, the spec's replacement applies: beat `oldfull:4` on the same openings, our 95% lower bound above 50%.
- [ ] **Step 4: Overfitting check, shipping Caissa:** `asm:IMAGE:14000000` against `old:400` (14M at 35,000 cycles per node, an earlier figure), `openings_asm.txt` offset 300, count 100. Pass: 95% lower bound above 50%.
- [ ] **Step 5: Finish line.** `asm:IMAGE:14000000` against `colossus`, `openings_final.txt` offset 0, count 200. Pass: at least 65% over the 400 games, no illegal move or crash, our total at most Colossus's. Report the 95% interval.
- [ ] **Step 6: If any check fails,** improve as in Task 10 Step 5 and repeat this task from Step 1. The finish line then uses offset 200, then 400; Steps 2 and 4 use a new set from `make_openings.py`. The final set holds three attempts; after the third, or after three improvements in a row that each gain less than 10 Elo, stop and bring the user the numbers.
- [ ] **Step 7:** Commit `docs(core): finish line result`.

---

## Stage 5: embedding

### Task 12: Remaining host calls

**Files:** Modify `core/6502/api.s`, `core/6502/fen.s`, `core/6502/sim/core_sim.c`; create `core/test/test_embed.py`.

**Interfaces:**
- `set_board`: IN points to 70 bytes: 64 piece codes from a8 to h8 down to h1, side, castling, en passant square or `$FF`, clock, move number (2). Same checks and list order as `set_fen`, so play is identical.
- `make` appends the move to LOG while LOG_COUNT is below LOG_MAX. `take_back` replays the log without its last move from the stored start position.
- `legal`: COUNT moves at LIST, valid until the next call. `state`: GAME_STATE 0 in play, 1 check, 2 checkmate, 3 stalemate, 4 third repetition, 5 fifty moves, 6 insufficient material; mate comes first.

- [ ] **Step 1: Write failing tests** against python-chess in 200 seeded games of up to 300 half-moves: the set of legal moves and the state after every move; `set_board` and `set_fen` give equal state bytes; take-back to the start equals the stored state at every step, repetition history included; a full log keeps play going, writes nothing past its end, and take-back then gives status 3; the same at the start of the game and with LOG 0; a new position empties the log; a promotion with each piece, and an illegal move gives status 2 and changes nothing.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** Poll the callback once per replayed move and ignore its answer: a half-finished replay has no position. An overflowed log stays unusable until the next position is set.
- [ ] **Step 4:** Run. Expected: pass. Record the cycles of a take-back after 300 half-moves.
- [ ] **Step 5:** Commit `feat(core): take-back, legal moves and game state for hosts`.

### Task 13: Configurations, memory, interrupts and cancel

**Files:** Modify `core/Makefile`, `core/6502/layout.inc`, `core/test/test_embed.py`.

**Interfaces:** for example `make core-image BASE=0x2000 WORK=0x8000 TT=0x9000 TT_KB=4 ZP=0x02 BOOK=1 OUT=...`. BASE, WORK and TT are page-aligned; left out, WORK is the first page after the image and TT the one after WORK. The build checks the ranges as in Task 2 and that they do not overlap.

- [ ] **Step 1: Write failing tests:** builds at `BASE` `$0900`, `$2000`, and `$4000` with WORK at `$3000` and TT at `$C000`, and with `ZP` `$02` and `$A0`, all play as the model; `TT_KB` 0 and 2 equal the model built with 0 and 256 entries. With the simulator's memory hooks over a whole game: no access to `$D000-$FFFF` or the ROM areas, writes only to WORK, TT, the zero-page range, the parameter block, the log and the stack; at most 48 bytes of stack; the I flag never changes. An interrupt every 1,000 cycles that changes only its own memory leaves results equal. Calls with D or I set return right results and the same flags. Cancel at 200 seeded poll numbers: a legal move, the position unchanged, and the next search works. WORK, TT and parameter block saved, overwritten and put back give the same next search.
- [ ] **Step 2:** Run. Expected: failure for the options not yet supported.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** Run, and `test-exact` for `TT_KB` 0 and 2. Expected: pass.
- [ ] **Step 5:** Commit `feat(core): relocatable image with chosen table size`.

### Task 14: Opening book

**Files:** Create `core/train/make_book.py`, `core/6502/book.bin`, `core/6502/book.s`; modify `core/6502/api.s`, `core/test/test_embed.py`, `core/RESULTS.md`.

**Interfaces:** Format: entry count (2 bytes), then entries of hash bits 8 to 31 and the move; at most 409 entries, 2,047 bytes. `BOOK=1` links it. When FLAGS bit 0 is set and a legal book move exists, `search` returns it with SCORE, NODES_DONE and DEPTH_DONE 0.

- [ ] **Step 1: Write failing tests:** every book move is legal in its position; no two entries share the hash bits; the assembly answers every entry with its move; with FLAGS 0, with `BOOK=0` and outside the book it searches as before; an entry whose move is illegal in the position is ignored; the same inputs build the same file; size at most 2,048.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** The lines are the engine playing itself from the start position. For the side with the book: its move at 200,000 nodes. For the other side: every reply whose score at 2,000 nodes is within 60 of the best, equally likely. Expand the likeliest position first, for a White and a Black book, until 409 entries. No other source.
- [ ] **Step 4:** Run. Expected: pass. Grade the book moves with Stockfish for the report only; list those losing more than 100cp in `RESULTS.md`.
- [ ] **Step 5:** Commit `feat(core): opening book from self-play`.

### Task 15: Header, example hosts and VICE check

**Files:** Create `core/6502/include/caissa_core.h`, `core/6502/host/example.c`, `core/6502/host/example.bas`, `core/test/vice_check.py`, `core/6502/EMBEDDING.md`; modify `core/Makefile`, `core/RESULTS.md`.

**Interfaces:**
- `caissa_core.h`: `struct caissa_params` at `CAISSA_BASE + 0x40`, one inline function per call, and constants for status and state. `_Static_assert` pins every offset.
- `example.c`, built with `mos-c64-clang`: loads the image, plays both sides for 10 half-moves at 100 nodes, then searches with a limit of 300 jiffies while its own raster interrupt counts frames, cancels one search by key, takes back 3 half-moves, prints each result, and restores the screen. Its callback is assembly outside the engine's zero page.
- `example.bas`: loads the image, fills the parameter block with POKE, calls with SYS, prints the move.

- [ ] **Step 1: Write the check** `vice_check.py`: start `/usr/local/bin/x64sc` with the remote monitor (the `_Monitor` class of `tools/vice_caissa.py` does this), run both hosts, and read results from memory. Assert: moves, scores and nodes equal the model's; the timed search returns within 300 to 310 jiffies; frames were counted throughout; the cancelled search returned a legal move; zero page and BASIC work after return, shown by a PRINT. Run it for PAL and NTSC.
- [ ] **Step 2:** Run. Expected: failure, no host yet.
- [ ] **Step 3: Implement** header and hosts.
- [ ] **Step 4:** Run `python3 core/test/vice_check.py`. Expected: pass on both. It is not part of `make test`. Record the cycles VICE needs for one search beside the simulator's; VICE's are higher because the screen takes cycles.
- [ ] **Step 5: Write `EMBEDDING.md`:** memory map, jump table, parameter block, status codes, build variables; that callback and interrupts must stay out of the engine's zero page and that a C callback therefore needs assembly or another `ZP`; that only `stop` may be called during a search; how to save or drop a game; the most cycles between polls and of a take-back, as measured.
- [ ] **Step 6:** Run `make -C core test`, `make -C core test-exact` and `make -C core test-san`. Expected: pass. If the engine code changed since Task 11, repeat Task 11 Step 5 only if a move, score, node count or the cycles per node changed; it then needs unused final openings.
- [ ] **Step 7:** Commit `feat(core): embedding contract, example hosts, VICE check`.
