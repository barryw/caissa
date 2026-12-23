# Lean Core: Match Rig and Prototype Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a fair two-colour Colossus match rig and a new C prototype engine that scores at least 60% against Colossus 4.0 at 1,750 nodes per move.

**Architecture:** One Python match runner plays any two engines, including the real Colossus on the 6502 simulator. The prototype in `core/model/` is an original C engine limited to operations the 6502 can reproduce exactly. Two evaluations compete, then search features are added one at a time on match evidence.

**Tech Stack:** C99 (`cc`), Python 3 with python-chess and numpy, llvm-mos assembler, existing `tools/fast6502_bridge/cpu6502.c` and `tools/fastcolossus`.

**Spec:** `docs/superpowers/specs/2026-12-22-lean-c64-core-design.md`. This plan covers spec stages 1 and 2. Stages 3 to 5 (assembly and embedding) get a second plan after the gate in Task 12, because the winning evaluation fixes their data layouts.

## Global Constraints

- No code, tables, weights, or opening lines copied from any other engine. Do not disassemble Colossus. Do not copy source from this repo's `src/`.
- Weights are learned only from this engine's own self-play. Stockfish may filter openings for balance and grade moves in reports; it never supplies training labels.
- Prototype arithmetic: 8- and 16-bit integers with wraparound; 32-bit hash handled as bytes. No recursion in search, no heap allocation, no floating point outside training tools.
- Memory limits: evaluation data 8 KB, transposition table 4 KB, working memory 4 KB.
- Match budget: 14M cycles per move for Colossus-equal time; 1,750 nodes per move for the prototype, main plus quiescence.
- `src/` and the Nova build stay untouched. All new code is under `core/`. Work on branch `lean-core`.
- `make -C core test` finishes in about a minute. Matches run games in parallel, at most 8 workers.

## Review Focus

- A game longer than one Colossus screen (30+ full moves): replies must still be read for the correct ply. Pinned in Task 1.
- Promotion by either side, including our under-promotion: Colossus's board and ours must agree. Pinned in Task 1.
- A position with 200+ legal moves: no buffer overrun. Pinned in Task 5.
- A repetition that began before the search started: scored as a draw. Pinned in Task 7.
- A limit of 1 node, or a stop request at once: still returns a legal move. Pinned in Task 7.

## Files

| Path | Responsibility |
|---|---|
| `core/match/colossus.py` | drive one Colossus game: opening, moves, replies, cycles |
| `core/match/engines.py` | common engine adapter; model, old Caissa, Colossus |
| `core/match/run_match.py` | parallel paired games, adjudication, statistics, reports |
| `core/match/make_openings.py`, `openings_tune.txt`, `openings_final.txt` | opening sets |
| `core/model/position.{h,c}` | board, piece lists, make/unmake, hash, repetition |
| `core/model/moves.{h,c}` | staged generation, attacks, legality |
| `core/model/eval.h`, `eval_seed.c`, `eval_hand.c`, `eval_net.c` | evaluation interface and candidates |
| `core/model/search.{h,c}` | search and its feature switches |
| `core/model/main.c` | line protocol, perft, self-play data |
| `core/train/{dataset,fit_hand,fit_net}.py` | training |
| `core/6502/timing/` | throwaway timing kernels |
| `core/test/` | tests |
| `core/RESULTS.md` | every match result that supports a decision |

---

### Task 1: Colossus driver

**Files:** Create `core/match/colossus.py`, `core/test/test_colossus.py`, `core/Makefile` (targets `build`, `test`; builds `tools/fastcolossus/fastcolossus` if missing).

**Interfaces:**
- Consumes: `tools/match_fast.py` (`FastColossus`, `inject_move`, `pondered_move`), `tools/vice_colossus.py` (`screen_move_entries`, `legalize_from_to`).
- Produces: `class ColossusStall(Exception)`; `class ColossusGame` with `__init__(opening: list[str])`, `reply() -> tuple[chess.Move, int]` (move, cycles), `push(uci: str) -> None`, `board: chess.Board`, `close()`.

Verified recipe (2026-12-22): poke `$B49B=0` (prediction off) and `$B407=0` (book off). Poke key `$D3` (Shift-S) into the keyboard buffer: both sides become human. Enter the opening with `inject_move`, retrying until the ply appears. Poke key `$C7` (Shift-G): Colossus takes the side to move and thinks. After that, injecting our move makes it reply.

- [ ] **Step 1: Write failing tests**

```python
def test_plays_both_colours():
    for opening in (["e2e4","e7e5","g1f3","b8c6"], ["a2a3","h7h5","b1c3"]):
        before = chess.Board()
        for u in opening: before.push_uci(u)
        mv, cyc = ColossusGame(opening).reply()
        assert mv in before.legal_moves
        assert 1_000_000 < cyc < 80_000_000

def test_long_game_stays_in_sync():      # 40 full moves, our side plays seeded random legal moves
    # every reply is legal on our board; at the end the board read from $A700 or
    # the drawn board matches g.board's occupancy

def test_promotions_agree():             # play a scripted line reaching queen and knight promotion by us
    # next Colossus replies stay legal for 5 moves

def test_cycles_are_deterministic():     # same opening twice -> same move and same cycles
```

- [ ] **Step 2:** Run `python3 -m pytest core/test/test_colossus.py -q`. Expected: import failure.
- [ ] **Step 3: Implement.** Step the simulator in 500,000-cycle chunks. `reply()` counts cycles until the ply appears. If the displayed `Positions=` value is unchanged for 6M cycles and a best line is shown, accept its first move and charge cycles only up to the last change. Raise `ColossusStall` if there is no reply by 700M cycles or the move is not legal. If a Colossus pawn reaches the last rank, read the promoted piece from the board, not from the move text; if it cannot be read, raise `ColossusStall`.
- [ ] **Step 4:** Run the tests. Expected: 4 passed.
- [ ] **Step 5:** Commit `feat(match): drive Colossus from any opening with either colour`.

### Task 2: Opening sets

**Files:** Create `core/match/make_openings.py`, both opening files, `core/test/test_openings.py`.

**Interfaces:** Produces `load_openings(path) -> list[list[str]]`; one opening per line as UCI moves.

- [ ] **Step 1: Write failing tests:** 400 tuning and 600 final openings; each is 4 to 8 legal half-moves; no check or finished game at the end; no final position (placement, side, castling, en passant) repeated within or between the files; both sides to move appear in 40 to 60% of each file.
- [ ] **Step 2:** Run them. Expected: files missing.
- [ ] **Step 3: Implement** seeded random legal play (seed 20261222), keeping positions Stockfish scores within 60cp at 200,000 nodes. Never use a book or database.
- [ ] **Step 4:** Run the tests. Expected: pass.
- [ ] **Step 5:** Commit `feat(match): original balanced opening sets`.

### Task 3: Match runner and honest baseline

**Files:** Create `core/match/engines.py`, `core/match/run_match.py`, `core/test/test_match.py`, `core/RESULTS.md`.

**Interfaces:**
- Produces: `class Engine` with `new_game(opening)`, `go() -> tuple[chess.Move, int]` (move, cost), `push(uci)`, `close()`. Factory `make_engine(spec: str) -> Engine`. Specs: `colossus`, `colossus:long`, `old:NODES` (old Caissa C64 selective build), `oldfull:DEPTH`, `model:BINARY:NODES[:option=value,...]`.
- CLI: `run_match.py A B --openings FILE --offset N --count N --workers 8 [--sprt LO HI] [--out DIR]`. Plays each opening twice with colours swapped. Writes PGN and `result.json`.
- `score_stats(w, d, l) -> dict` with `score`, `lo95`, `hi95`, `elo`. `sprt(w, d, l, lo, hi, alpha=.05, beta=.05) -> "accept" | "reject" | "continue"`.

- [ ] **Step 1: Write failing tests** with scripted fake engines:

```python
def test_material_adjudication_needs_ten_half_moves()  # +500cp for 9 half-moves: play on; for 10: win
def test_300_half_moves_is_a_draw()
def test_threefold_and_fifty_move_draws()
def test_illegal_move_by_our_engine_is_a_loss()
def test_stall_replaces_opening_for_both_colours()     # and is counted in the report
def test_over_five_percent_replacements_voids_run()
def test_score_stats(): s = score_stats(100,0,100); assert s["score"]==.5 and .42<s["lo95"]<.44
```

- [ ] **Step 2:** Run them. Expected: import failure.
- [ ] **Step 3: Implement.** Piece values for adjudication: 100, 300, 300, 500, 900. Build old Caissa binaries into `core/build/` with `cc -O3 -w -D__mos__` (add `-DCREF_SEARCH_SELECTIVE=1` and `search_selective.c` for `old`); never write to the repo's `build/`. The report states that old Caissa receives no game history.
- [ ] **Step 4:** Run the tests. Expected: pass.
- [ ] **Step 5: Baseline.** Run `old:400` against `colossus`, 100 tuning openings. 400 nodes is 14M cycles at its measured 35,000 per node. Expected: old Caissa well below 50%. Record score, interval, both sides' cost, and stall count in `RESULTS.md`. If it scores 40% or more, stop: the rig or the premise is wrong.
- [ ] **Step 6: Long-time feasibility.** For `colossus:long`, poke `$B469=2` and `$B46E=2`, with `$B468`, `$B46A`, `$B46F` at 0. Play 10 full games. Record median cycles and stalls. Mark the level usable only if there are no stalls and the median is 40M to 90M; otherwise record that the spec's replacement check applies.
- [ ] **Step 7:** Commit `feat(match): paired match runner and measured baseline`.

### Task 4: Position

**Files:** Create `core/model/position.{h,c}`, `core/test/test_position.c`; extend `core/Makefile`.

**Interfaces:**
- Produces:

```c
typedef uint16_t Move;   /* low byte: from; high byte: to (0x88 squares).
                            bits 3 and 7 of the high byte: promotion 0=Q 1=R 2=B 3=N.
                            A promotion is any pawn move to the last rank. 0 = none. */
enum { EMPTY, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };  /* black pieces add 8 */
typedef struct Position Position;  /* board[128], slot[128], list_sq[2][16], list_piece[2][16],
                                      side, castle, ep, halfmove, hash, eval state, undo by ply */
bool pos_from_fen(Position *, const char *);      /* false on malformed or impossible input */
void pos_to_fen(const Position *, char out[96]);
void pos_make(Position *, Move);   void pos_unmake(Position *);
void pos_make_null(Position *);    void pos_unmake_null(Position *);
void pos_commit(Position *, Move);                /* game move: keeps repetition history, resets ply */
bool pos_is_repetition(const Position *);         /* current position seen before since last irreversible move */
uint32_t pos_compute_hash(const Position *);
```

King is always list slot 0; a captured slot holds square `0xFF`. Search depth limit `MAX_PLY` is 32.

- [ ] **Step 1: Write failing tests:** FEN round trip on the six perft positions in Task 5; rejects missing king, 17 pieces on a side, pawn on the last rank, and side not to move in check; 1,000 seeded random games where every make then unmake restores the struct byte for byte and `hash == pos_compute_hash`; en passant square enters the hash only when a capture is possible; repetition found across `pos_commit` and not across a capture or pawn move.
- [ ] **Step 2:** Run `make -C core test`. Expected: build failure.
- [ ] **Step 3: Implement.** Generate hash constants at build time from an original seeded xorshift generator. The random games use a slow test-only legal move generator, replaced in Task 5.
- [ ] **Step 4:** Run the tests, also with `-fsanitize=address,undefined`. Expected: pass.
- [ ] **Step 5:** Commit `feat(core): position with piece lists and exact undo`.

### Task 5: Moves

**Files:** Create `core/model/moves.{h,c}`, `core/model/main.c` (`perft FEN DEPTH`), `core/test/test_perft.py`, `core/test/test_moves.c`.

**Interfaces:**
- Produces: `int gen_captures(const Position *, Move *)` (captures, en passant, all promotions); `int gen_quiets(const Position *, Move *)` (the rest, with castling); `bool move_pseudo_legal(const Position *, Move)`; `bool move_legal(const Position *, Move)` (given pseudo-legal); `bool square_attacked(const Position *, uint8_t sq, uint8_t by_side)`; `bool in_check(const Position *)`; `int8_t exchange_sign(const Position *, Move)` (-1 when a capture loses material). `MAX_MOVES` is 224.

- [ ] **Step 1: Write failing tests.** Perft counts must equal python-chess for these positions, to depth 4 (depth 5 for the first, third, sixth):

```
startpos
r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1
8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1
r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1
rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8
n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1
```

Also: `R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1` yields 218 legal moves with sanitizers clean. For every pair of squares in 2,000 random positions, `move_pseudo_legal` agrees with membership in the generated lists. `exchange_sign` is -1 for queen takes a pawn-defended pawn and not -1 for pawn takes queen.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** `move_legal` skips the attack test unless the king moves, the move is en passant, the side is in check, or the mover shares a line with its king.
- [ ] **Step 4:** Run. Expected: all counts exact. Cache python-chess counts in `core/test/perft_expected.json` so the test stays fast.
- [ ] **Step 5:** Commit `feat(core): staged move generation, perft exact`.

### Task 6: Evaluation interface and seed

**Files:** Create `core/model/eval.h`, `core/model/eval_seed.c`, `core/test/test_eval.c`.

**Interfaces:** Produces `void eval_reset(Position *)`, `void eval_piece(Position *, uint8_t piece, uint8_t sq, int8_t sign)` (called by make/unmake for each piece added or removed), `int16_t eval(const Position *)` (centipawns, side to move's view, within ±10000). Build variable `EVAL=seed|hand|net` picks the file.

- [ ] **Step 1: Write failing tests:** start position is 0; mirroring colours keeps the score; incremental state equals `eval_reset` after 1,000 random games; an extra queen scores above +600.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement** the seed as material (100, 300, 300, 500, 900) plus a formula-generated centre bonus of 0 to 20cp by distance from the centre. It exists only to start self-play.
- [ ] **Step 4:** Run for `EVAL=seed`. Expected: pass.
- [ ] **Step 5:** Commit `feat(core): evaluation interface with seed evaluation`.

### Task 7: Base search and engine protocol

**Files:** Create `core/model/search.{h,c}`, `core/test/test_search.c`; extend `main.c`.

**Interfaces:**
- Produces:

```c
typedef struct { uint32_t nodes; uint8_t depth; bool (*stop)(void *); void *ctx; } Limits; /* 0 = none */
typedef struct { Move best; int16_t score; uint32_t nodes; uint8_t depth; } Result;
void search(Position *, const Limits *, Result *);
void search_clear(void);                       /* new game */
bool search_set_option(const char *name, int value);
```

- Line protocol on stdin/stdout: `new`; `position startpos|fen FEN [moves ...]`; `option NAME VALUE`; `go nodes N [depth D]` answers `move UCI score CP nodes N depth D`; `quit`.
- Mate score is `30000 - ply`.

- [ ] **Step 1: Write failing tests:** mates in 1, 2, and 3 found (two original positions each, verified by python-chess enumeration); stalemate scores 0; `nodes=1` and an immediately true `stop` return a legal move; node count never exceeds the limit; winning side avoids, and losing side takes, a repetition begun in `pos_commit` history; halfmove 100 is a draw unless it is mate; no legal moves gives `best == 0`; the same input after `search_clear` gives the same move, score, and nodes.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement** with an explicit ply-indexed stack: iterative deepening, alpha-beta, quiescence on captures and promotions (all evasions when in check), staged ordering, capture order by victim then attacker, and a 512-entry, 8-byte transposition table. When a limit interrupts an iteration, use its best move only if its first root move finished; otherwise use the previous iteration's.
- [ ] **Step 4:** Run, with sanitizers. Expected: pass.
- [ ] **Step 5: Smoke match.** `model:...:1750` against `colossus`, 20 openings. Record the score. No pass mark; illegal moves or crashes must be 0.
- [ ] **Step 6:** Commit `feat(core): non-recursive search and engine protocol`.

### Task 8: Self-play data

**Files:** Extend `main.c`; create `core/train/dataset.py`, `core/test/test_dataset.py`.

**Interfaces:**
- CLI: `model gen SEED GAMES NODES OUT`. Each game starts with 8 random legal half-moves, then plays at `NODES`.
- Record, 36 bytes little-endian: 32 bytes board (4 bits per square, a1 first), `u8` side, `u8` result from White's view (0 loss, 1 draw, 2 win), `i16` search score from White's view.
- `load(paths) -> numpy structured array`; `split(data, seed) -> (train, validation)`, split by game so one game never spans both. Games are separated by an all-`0xFF` record.

- [ ] **Step 1: Write failing tests:** record round-trips to a FEN placement; recorded results agree with replayed game ends; positions in check, or whose best move is a capture, are excluded; train and validation share no game; same seed gives an identical file.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** Run. Expected: pass.
- [ ] **Step 5:** Commit `feat(train): deterministic self-play data`.

### Task 9: Hand-designed evaluation

**Files:** Create `core/model/eval_hand.c`, `core/model/hand_weights.h` (generated), `core/train/fit_hand.py`; extend `test_eval.c`.

**Interfaces:** CLI `model features IN OUT` writes each position's sparse feature indices and counts, so training uses the C definitions. `fit_hand.py DATA... --out hand_weights.h`.

Features, each with a middlegame and endgame weight: material, piece-square, passed pawn by rank, isolated, doubled, bishop pair, rook on open and half-open file, king shelter pawns by file distance, mobility for knight, bishop, and rook. Pawn terms use a 64-entry pawn-hash cache. Total tables at most 8 KB.

- [ ] **Step 1: Write failing tests:** Task 6 tests under `EVAL=hand`; the dot product of exported features and weights equals `eval()` within 1cp on 10,000 positions; cached and uncached pawn scores match; `sizeof` all tables is at most 8192.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement.** Fit by logistic regression to `0.7 * game result + 0.3 * sigmoid(search score)`; pick the scale on validation data.
- [ ] **Step 4: Train three rounds.** Each round generates 40,000 games at 1,000 nodes with the current best evaluation (round 1 uses the seed), refits, then plays the previous best at 1,750 nodes. Keep the new weights only on SPRT `[0, 10]` accept.
- [ ] **Step 5:** Run tests; record every round in `RESULTS.md`. Expected: round 1 beats the seed.
- [ ] **Step 6:** Commit `feat(core): hand-designed evaluation learned from self-play`.

### Task 10: Tiny network evaluation

**Files:** Create `core/model/eval_net.c`, `core/model/net_weights.h` (generated), `core/train/fit_net.py`; extend `test_eval.c`.

**Interfaces:** `fit_net.py DATA... --hidden 8|16 --out net_weights.h`. Shape: 768 inputs per view (own/other colour, six pieces, 64 squares; Black's view is mirrored), shared hidden layer, 16-bit accumulators, activation clipped to 0..127, both views (side to move first) into one output, 8-bit weights.

- [ ] **Step 1: Write failing tests:** Task 6 tests under `EVAL=net`; the quantised Python calculation equals C exactly on 10,000 positions; no 16-bit accumulator can overflow with any legal piece set, proven from weight bounds; the 8-unit version's data, including multiplication tables, is at most 8192 bytes.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement** training in numpy with hand-written gradients and Adam. Check gradients against finite differences to a relative error of 1e-4.
- [ ] **Step 4: Train** 8 and 16 units on all self-play data from Task 9, then one further round of 40,000 games from the better network. Use the Task 9 target and acceptance rule.
- [ ] **Step 5:** Run tests; record results in `RESULTS.md`. Commit `feat(core): tiny network evaluation learned from self-play`.

### Task 11: Evaluation contest at measured cost

**Files:** Create `core/6502/timing/{hand,net8,net16}.s`, `core/6502/timing/run_timing.c`, `core/test/test_timing.py`.

**Interfaces:** `run_timing KERNEL IN` prints average cycles for one piece update and one evaluation. Consumes `cpu6502.h` and the llvm-mos toolchain at `~/Git/llvm-mos/build/bin`.

- [ ] **Step 1: Write failing tests:** each kernel gives the same values as the C evaluation on 500 positions.
- [ ] **Step 2:** Run. Expected: failure.
- [ ] **Step 3: Implement** only the update and evaluation inner loops. These are throwaway; no other assembly is written in this plan.
- [ ] **Step 4: Compute each candidate's node limit.** Instrument the model for piece updates and evaluations per node over 200 positions. Cycles per node = `5,600 + updates * update cycles + evaluations * evaluation cycles` (5,600 is the spec's non-evaluation budget). Node limit = `14,000,000 / cycles per node`.
- [ ] **Step 5: Contest.** Play the candidates at their own limits, 4,000 games per pair, then the top two against Colossus on 100 tuning openings each. The higher self-play score wins. If the 95% interval includes 50%, choose the hand-designed evaluation. A 16-unit network may win only if the spec's 32 KB total still holds.
- [ ] **Step 6:** Record costs, limits, and scores in `RESULTS.md`; set the default `EVAL`. If the winner's node limit is below 1,750, use the lower limit for Task 12 and say so in the report. Commit `feat(core): choose evaluation at equal cycles`.

### Task 12: Search strength and the 60% gate

**Files:** Modify `core/model/search.c`, `core/test/test_search.c`, `core/RESULTS.md`.

**Interfaces:** Each feature is a `search_set_option` switch: `pvs`, `aspiration`, `nullmove`, `killers`, `history`, `lmr`, `check_ext`, `rfp`, `futility`, `lmp`, `see_prune`.

- [ ] **Step 1: For each feature, in that order:** add a test that it is off by default and that turning it on keeps every Task 7 test passing. For `nullmove`, also test that it is skipped when in check and when the side has only king and pawns.
- [ ] **Step 2:** Implement that feature. The root never prunes a legal move. Working memory stays within 4 KB, so `history` is indexed by piece and destination square with 8-bit values.
- [ ] **Step 3:** Play it against the current best at the Task 11 node limit, SPRT `[0, 10]`, at most 8,000 games. Accept: turn on by default. Otherwise: delete the code. Record either way. Commit each accepted feature separately.
- [ ] **Step 4: Retrain** the winning evaluation on 80,000 new games with the finished search. Keep it only on SPRT accept.
- [ ] **Step 5: Tune** pruning margins and reduction limits by self-play, one parameter group at a time, same acceptance rule.
- [ ] **Step 6: Gate match.** Play Colossus over 100 tuning openings not used in an earlier gate attempt (`--offset`).

Expected: score at least 60%. Also report the 95% interval, both sides' costs, and stalls.

- [ ] **Step 7: If below 60%,** grade our 100 worst moves with Stockfish, group them by cause (evaluation, pruning, horizon), fix the largest group, and repeat from Step 3. After three straight rounds that each gain less than 10 Elo in self-play, stop and bring Barry the numbers. Never lower the gate or touch `openings_final.txt`.
- [ ] **Step 8:** On a pass, commit `feat(core): prototype passes the Colossus gate`, then write the stage 3 to 5 plan from the measured design.
