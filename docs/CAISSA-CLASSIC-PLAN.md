# Caïssa Classic

**The approach has changed: [CLASSIC-DESIGN.md](CLASSIC-DESIGN.md) is what is built.** Section 2 here still describes where the network sits in the 6502 code.

**Goal:** ship an optional, fully classical 6502 evaluator for The Final Frontier while keeping the existing neural build as the default. Share the search, rules, move generator, transposition table, game API and platform hosts. Choose the evaluator at build time. Keep that choice independent of C64 versus [Plus/4](PLUS4-PORT-PLAN.md).

**Status:** the [host prototype](#host-prototype) below passes the checks listed here on [4840508](https://github.com/barryw/caissa/tree/48405080aa0c855153f2353ef49b1612d1757f27). The production targets, 6502 implementation, performance and tournament eligibility are still open.

## Start here

Run this from the repository root with a C99 compiler, POSIX shell, sed and mktemp. It extracts the single shell block at the end of this document and runs the full probe in a temporary directory. Review the block first. Omit `full` to skip the longer 512-entry search suite.

```bash
sed -n '/^```sh$/,/^```$/p' docs/CAISSA-CLASSIC-PLAN.md | sed '1d;$d' | sh -s -- full
```

The probe keeps the original C search and position code. It replaces the model's 34-byte evaluation state with one 16-bit signed total. It uses hand-set material values, pawn advancement and simple square bonuses. This is a correctness baseline. The score belongs to White until the final side-to-move conversion. No trained weights, curve lookups or network calls are needed.

| Check at the source revision above | Observed result |
|---|---|
| Position and move suites | Both passed |
| Adapted evaluator suite | 116,246 plies, including 369 en passant captures, 104 castles and 1,118 promotions |
| Search with 0, 256 and 512 TT entries | All three configurations passed |
| Default search versus minimax | 640 of 640 comparisons agreed |
| Table checks with extensions | 2 of 508 scores differed within the existing test tolerance, then 0 of 504 with the quiescence table disabled |

The comparison is with minimax using **the same classical evaluator**. It establishes neither agreement with the neural engine nor an Elo estimate. The probe edits temporary copies by matching the current source layout. On a later checkout, verify which checks survived or run it against the pinned sources. Retire the text substitutions in the production implementation.

## Tournament constraints

- Target a 6502 at 5 MHz with real-time clocks. The stated hardware reference is 5–6 MHz, 32–64 KB ROM and the Nigel Short's 8 KB RAM. Search techniques are allowed. No neural evaluation.
- Start with hand-set values. Treat permission for offline Texel tuning and the exact RAM accounting as unresolved. Neither blocks the baseline. Keep a reproducible hand-set configuration even if tuning is approved.
- Count resident image, writable code and scratch in the image, WORK, TT, zero page, stack, move log and host memory separately. The present 4 KB WORK plus 4 KB TT already fills 8 KB before overhead. Produce maps for 0, 2 and 4 KB TT. Do not call a RAM-loaded, self-modifying image ROM-compatible. If literal ROM execution is required, scope that as separate work.
- Time control is 40 moves in 120 minutes. Manual move entry can overrun the clock. Warn and permit continued play. Confirm subsequent controls before making them defaults. Keep timing and operator support in the host.

## 1. Land the C model and build switch

1. Capture default neural image hashes, map, toolchain versions and fixed-search results from a clean checkout. Keep existing commands and output paths working by default. Introduce `EVAL=neural` and `EVAL=classical`. Reject unknown values. Never select an evaluator by platform.
2. In [model/eval.h](../model/eval.h), select the state at compile time. Keep the four functions below. Move the prototype implementation into `model/eval_classical.c`. Keep [model/eval_curve.c](../model/eval_curve.c) unchanged. Pass the same selection to every translation unit that includes `Position`.
3. Update [Makefile](../Makefile) model sources, dependencies, test-specific source lists, simulator links and generated files. Separate build trees by evaluator, including helper executables, symbols, headers, match runners and package inputs. Record build flags in dependencies. Before the assembly port exists, fail clearly on a request for a classical image.
4. Split shared and neural-only checks in [tests/test_eval.c](../tests/test_eval.c). Preserve every neural test. Add a classical oracle that recomputes scores directly from the board independently of the incremental update routine. The probe's rebuild uses the same piece formula and cannot catch a shared formula error.

| Existing call | Classical contract |
|---|---|
| `eval_reset` | Recompute the White-relative total from the current board. |
| `eval_root` | Rebuild the same total with no king-dependent board flip. |
| `eval_piece` | Add or subtract one signed piece contribution. Preserve the exact, unclamped state for undo. |
| `eval` | Convert to the side to move, clamp to ±10,000 centipawns, preserve mate-score separation. |

**Exit:** run both C suites and sanitizers. Cover promotions including capture and underpromotion, en passant, both castles, null moves, interrupted searches, replay, deep undo and color symmetry. Check bounds on accepted positions with many promoted pieces. Build neural → classical → neural without cleaning and compare to clean builds. The original neural image must still match.

## 2. Port the baseline to 6502

The costliest integration point is [position.s](../src/position.s). Its move paths maintain neural state and sometimes defer work until after a table lookup. Swapping the final scoring routine alone would leave most of that work active.

- **Tables.** Separate common output from neural-only generation in [gen_tables.c](../src/gen_tables.c). Generate signed square bonuses from the baseline formula, using the engine's 0x88 mapping and rank reflection for Black. Keep material in 16 bits. Test all piece, color and square combinations. Exclude curve weights, response tables, neural calibration checks and promotion-unit constants from Classic.
- **Updates.** In [layout.inc](../src/layout.inc) and [eval.s](../src/eval.s), isolate accumulator storage, patching and undo logs behind the neural build. For Classic, begin with a running total and a 16-bit saved value per active ply. Apply deltas eagerly, restore on unmake, and leave the White-relative total alone on null moves. Verify all early returns and illegal-move rollbacks. Prefer assembly macros or direct calls with no runtime dispatch.
- **Search.** Audit `seen`, `update_late`, `update_quiet`, `update_capture`, promotion events, deep positions and `pass_views`. Preserve hash and table control flow when removing deferred evaluation. Keep [search.s](../src/search.s) and [model/search.c](../model/search.c) shared. Preserve the biased assembly score convention (score + $8000, low byte in A, high byte in X) at the raw evaluation boundary.
- **Endgames.** Route the direct `evaluate_net` call in [bareking.s](../src/bareking.s) through the selected raw scorer. Preserve mate material tests, draw logic, drive-to-mate bonuses and clamps. Do not recurse into the bare-king dispatcher.
- **Layout.** Audit [link.ld](../src/link.ld), including the fall-through from `position_end` into `update_quiet` and the paired evaluator patch offsets. Retain neural assertions and add Classic-specific checks. Keep the current offsets for the first release. The 8 KB evaluation slot is reserved before the game interface, so reducing table bytes alone does not shrink the image.
- **Verification.** Adapt [shadow.c](../tools/sim/shadow.c) and [core_sim.c](../tools/sim/core_sim.c) to the selected symbols and state. Keep reset, corruption and restoration checks for both implementations. Test deferred-search, TT-hit and full-depth paths explicitly.

**Exit:** for each profile compare its own C model with the 6502 on identical FENs, table state, depth and node limits. Require matching move, score, completed depth and node count. Inspect the Classic map for absent neural data and code. Preserve existing neural golden results. Test relocations, all TT sizes and the public API.

## 3. Earn each additional chess feature

Measure the baseline before adding terms. Try phase-dependent king tables, bishop pair, doubled and isolated pawns, passed pawns, king shelter, rook files and mobility in that order. Add one at a time. Test fixed-node chess quality and equal-time strength separately. Keep terms only when their contribution justifies their cycle and memory costs. Record rejected trials too.

Revisit capture deltas, futility margins, null-move decisions and winning thresholds after the score distribution stabilizes. The current constants reflect the existing evaluator. Keep identical search settings for the first A/B match, then test any recalibration separately. If offline tuning is permitted, document feature definitions and fit fixed coefficients against game outcomes with held-out games. Keep evaluation free of neural inference and distillation.

## 4. Qualify and package

The following are **proposed** commands after implementation. Run the equivalent neural jobs alongside them. Extend existing test targets so their tools actually select the requested profile.

```bash
make c-test EVAL=classical
make test-san EVAL=classical
make image EVAL=classical TT_KB=2
make game EVAL=classical TT_KB=2
make test EVAL=classical
make test-exact EVAL=classical
make test-place EVAL=classical
make test-game EVAL=classical
```

- Benchmark neural and Classic at stock PAL and nominal 5 MHz with matched TT, book, display, time controls and paired openings with colors reversed. Record cycles/node, depth, nodes, score, W/D/L and paired confidence intervals. Use fresh results for Classic. No strength claim from the neural release transfers.
- Give [clock.py](../tools/match/clock.py) a per-side cycle rate. Audit cycle budgets, reporting and simulated timer cadence. At 5 MHz, 120 minutes is 36 billion cycles. Use wide totals and preserve real-time timer rates. Validate on the intended Ultimate configuration, including manual entry after flag fall.
- Publish a distinct Classic artifact with source revision, evaluator, TT size, book status, memory map, tests and time-control instructions. Keep the default neural package unchanged. Document unresolved hardware or organizer questions before claiming compliance.

## Host prototype

Exact contents of `caissa-classical-probe.sh`. Keep this as the only fenced block labeled `sh` so the command above extracts it unambiguously.

```sh
#!/bin/sh
# From the Caissa checkout root, run sh /path/to/caissa-classical-probe.sh
# Host feasibility probe for 48405080. No changes to the checkout, no training.
# Use "full" as argument to add the longer default search tests.
set -eu
cc=${CC:-cc}
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir "$dir/model" "$dir/tests" "$dir/build"
cp model/position.[ch] model/moves.[ch] model/search.[ch] model/gen_hash.c "$dir/model/"
cp tests/oracle.h tests/test_position.c tests/test_search.c tests/test_moves.c "$dir/tests/"
# Only change the evaluation state. Preserve the public function signatures.
sed '/^typedef struct {$/,/^} EvalState;$/c\
typedef struct { int16_t score; } EvalState;
' model/eval.h > "$dir/model/eval.h"
# Keep start, extra queen, mirror and incremental tests. Drop NN-only tests.
sed -e '/#include "curve_weights.h"/d' -e '/^static void test_curve_bounds/,/^static void test_random_games/{ /^static void test_random_games/!d; }' -e '/^    test_curve_/d' -e '/^    test_king_half();/d' tests/test_eval.c > "$dir/tests/test_eval.c"
cd "$dir"
cat > model/classic.c <<'C'
#include "position.h"

/* Hand-set baseline. Each piece has a fixed score for each square.
 * Keep the running total in White's perspective, including during null moves. */
void eval_piece(Position *p, uint8_t pc, uint8_t sq, int8_t sign)
{
    static const int value[] = {0, 100, 320, 330, 500, 900, 0};
    int type = PIECE_TYPE(pc), black = PIECE_SIDE(pc);
    int x = sq & 7, y = (sq >> 4) ^ (black ? 7 : 0);
    int center = (x < 4 ? x : 7-x) + (y < 4 ? y : 7-y);
    int bonus = 0;
    switch (type) {
    case PAWN:   bonus = 5*y + 2*center; break;
    case KNIGHT: bonus = 6*center; break;
    case BISHOP: bonus = 3*center; break;
    case KING:   bonus = -3*center; break;
    }
    p->eval.score += sign * (black ? -1 : 1) * (value[type] + bonus);
}

void eval_reset(Position *p)
{
    p->eval.score = 0;
    for (int i = 0; i < 128; ++i)
        if (!OFF_BOARD(i) && p->board[i])
            eval_piece(p, p->board[i], i, 1);
}

void eval_root(Position *p) { eval_reset(p); }

int16_t eval(const Position *p)
{
    int score = p->side == BLACK ? -p->eval.score : p->eval.score;
    return score > 10000 ? 10000 : score < -10000 ? -10000 : score;
}
C
compile() { "$cc" -std=c99 -O3 -D_DEFAULT_SOURCE -Imodel -Ibuild "$@"; }
compile model/gen_hash.c -o build/gen_hash
build/gen_hash > build/hash_keys.h
for test in position moves eval; do
    compile "tests/test_$test.c" model/position.c model/moves.c model/search.c model/classic.c -o "build/$test"
    "build/$test"
done
sizes="0 256"
if [ "${1:-}" = full ]; then sizes="0 256 512"; fi
for size in $sizes; do
    # The test itself includes model/search.c.
    compile "-DTT_ENTRIES=$size" tests/test_search.c model/position.c model/moves.c model/classic.c -o build/search
    build/search
done
```
