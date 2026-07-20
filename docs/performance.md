# Performance and on-chip benchmark

This document tracks the shipping stock-C64 selective engine. Historical
full-width numbers are not interchangeable with it.

## Reproduce the measurements

```sh
# Build the cycle-exact image and prove it matches the C64-config host oracle.
SEARCH=selective tools/llvmmos_bench/build_caissa.sh 4 \
  tools/llvmmos_bench/regression_fens.txt

# Cycle and node averages over the 50-position corpus.
python3 tools/onchip_strength_vs_tc.py cycles --depths 1,2,3,4,5

# Per-function cycle profile.
tools/llvmmos_bench/caissa_prof "FEN" 4

# Release fidelity, golden-move, correctness, and speed gate.
make gate
```

`cref_mos` is compiled with the same C64 memory/search profile as the 6502
image. The validator requires identical moves and node counts, while `make
verify` covers exact perft, the 22,157-position evaluation oracle, search limits,
the opening book, tactical safety, and Nova's depth floor.

## Current stock-C64 curve

Cycle-exact 6502 image, 50 positions, 1 MHz:

| Completed depth | cycles/move | nodes + qnodes | cycles/node | time/move |
|---:|---:|---:|---:|---:|
| 1 | 4,330,993 | 89 | 48,467 | 4.3 s |
| 2 | 10,809,630 | 262 | 41,189 | 10.8 s |
| 3 | 29,990,578 | 853 | 35,140 | 30.0 s |
| 4 | 62,606,808 | 1,715 | 36,515 | 62.6 s |
| 5 | 153,887,911 | 4,464 | 34,472 | 154 s |

The old full-width baseline averaged 164.53M cycles at depth 4. The shipping
selective policy cuts that to 62.61M (61.9% less); completed depth 3 is 29.99M,
near Colossus's roughly 20M-cycle default move. A complex Kiwipete depth-4
position is still a 472M-cycle outlier, which is why production uses deadlines
and returns only completed iterative-deepening work.

Known book positions bypass search after legality and mate-in-one validation;
the initial position takes about 0.24M simulated cycles and returns `e2e4`.

## Effort levels

Both C64 and Nova use the shared presets:

| Level | Deadline | Stock-C64 typical completed depth |
|---|---:|---:|
| Easy | 5 s | 1 |
| Medium | 15 s | 2 |
| Hard | 45 s | 3 |
| Expert | 120 s | 4 |

Position complexity varies. The engine may spend the remainder of a deadline on
the next iteration, but an interrupted iteration is discarded. Levels do not
inject randomness, lower evaluation quality, or intentionally select an inferior
move. C64 adds an independent root scan for avoidable mate-in-one and immediate
major/minor hangs. Nova is full-width and completes depth 2 before its deadline
can stop search.

## Strength calibration

The shipping selective `cref_mos` was calibrated in 100 paired-color games per
depth against Stockfish 18 (`UCI_LimitStrength`, 0.1 s/move):

| Depth | Estimated Elo | Approximate 95% interval |
|---:|---:|---:|
| 1 | 1143 | 1069–1204 |
| 2 | 1333 | 1270–1393 |
| 3 | 1340 | 1251–1409 |
| 4 | 1349 | 1271–1414 |

These are short, noisy runs and should be read as a product calibration, not a
precise rating. The older ~1800 depth-6 result used a different full-width
profile and cannot be advertised as the stock-C64 Easy/Medium/Hard engine.

## Caïssa versus Colossus

| Engine/profile | useful search | cycles/move | cycles/node | approximate strength |
|---|---:|---:|---:|---:|
| Colossus 4.0 default | LA 3–4 | ~20M | ~6,700 | ~1650–1750 historical |
| Caïssa old full-width d4 | depth 4 | 164.53M | — | profile-dependent |
| Caïssa shipping selective d3 | depth 3 | 29.99M | 35,140 | ~1340 measured |
| Caïssa shipping selective d4 | depth 4 | 62.61M | 36,515 | ~1350 measured |

The 164M-versus-20M embarrassment is no longer the operative comparison: search
selectivity and lazy quiescence evaluation removed most of the per-move gap.
Colossus remains much cheaper per node and stronger at its default cycle budget.
Caïssa's remaining work is therefore honest: better selective-search judgment
and cheaper nodes, not merely another strength label.

On a faster 6502, divide cycle counts by clock MHz. At 12 MHz the table's depth
4 average is about 4.9 seconds; at 40 MHz it is about 1.5 seconds. Nova uses a
different full-width profile with a 40 KiB XRAM TT, so those divisors illustrate
clock scale but are not Nova benchmarks.

## Current hot-path distribution

On Kiwipete depth 4, the largest inclusive costs are quiescence 17.7%,
make/unmake 20.1%, attack detection plus SEE 22.3%, full evaluation 10.7%, and
ordering 9.0%. There is no single 8× fix left. Direct-check detection and a C
quiescence make/unmake fast path were implemented and measured, then rejected
because each made the 6502 image slower. Hot-path changes ship only when the
cycle-exact gate demonstrates a win.
