# Results

## 2026-12-22: baseline, old Caissa against Colossus Chess 4.0

Code: commit `35bbc67`. Run from the repo root:

    python3 core/match/run_match.py old:400 colossus \
        --openings core/match/openings_tune.txt --offset 0 --count 100 \
        --workers 8 --out core/build/baseline

Openings: the first 100 lines of `openings_tune.txt`, each played with both colours
(200 games). `openings_final.txt` was not touched.

**Old Caissa (400 nodes): +2 =8 -190, score 3.0%, 95% interval 1.4% to 6.4%, about -604 Elo.**

No openings replaced, no stalls, no illegal moves or crashes, no dropped keys retyped,
no replies taken from the best line. Endings: 152 material adjudications, 40
checkmates, 8 threefold repetitions.

| Cost per move | Moves | Median | Mean | Max | Total |
|---|---|---|---|---|---|
| Colossus, cycles (measured) | 5,807 | 14.0M | 15.9M | 150M | 92.2G |
| Old Caissa, nodes + qnodes | 5,860 | 400 | 396 | 400 | 2.32M |
| Old Caissa, cycles (estimate) | | 14.0M | 13.9M | | 81.3G |

Limits of this measurement:

- Old Caissa was not run on a 6502. It is the C64 selective build compiled natively
  (`-D__mos__`), and its cycles are nodes times 35,000, a figure measured earlier and
  not re-measured here.
- Its opening book was off, as Colossus's is. It gets a FEN only, so no game history:
  it cannot see repetitions.
- Colossus ran at its default level with book and pondering off. Its cycles are
  counted in 0.5M steps and include listing our move (about 1M cycles).
- The interval is a Wilson interval that treats the 200 games as independent, though
  they are played in pairs.
- 76% of games ended by adjudication, not on the board.

## 2026-12-22: `colossus:long` is usable at `$B469` = `$B46E` = 45

Code: commit `6289628`.

    python3 core/match/run_match.py old:400 colossus:long \
        --openings core/match/openings_tune.txt --offset 100 --count 5 \
        --workers 8 --out core/build/long

10 games (+0 =0 -10 for old Caissa), 240 Colossus moves: **median 51.8M cycles**, mean
59.8M, max 268M. No stalls, replaced openings, retypes or best-line replies; no move
came near the 700M limit. The bar was no stalls and a median of 40M to 90M.

Every value tried, with `$B468`, `$B46A` and `$B46F` at 0:

| `$B469` = `$B46E` | Games | Colossus moves | Median cycles | Mean | Max |
|---|---|---|---|---|---|
| 2 | 10 | 344 | 5.0M | 5.8M | 23M |
| 10 (default level, the baseline above) | 200 | 5,807 | 14.0M | 15.9M | 150M |
| 30 | 4 | 139 | 33.0M | 37.9M | 144M |
| 45 (probe) | 4 | 100 | 53.8M | 59.2M | 200M |
| 45 | 10 | 240 | 51.8M | 59.8M | 268M |
| 60 | 4 | 105 | 66.0M | 77.7M | 261M |

The byte is read as a plain binary number (about 1.1M to 1.4M cycles per unit). Which
values Colossus's own time menu can produce was not established; 45 was chosen as
mid-range, with a mean near the spec's "about 60M".

## 2026-12-22: smoke match, base search with the seed evaluation

Code: the commit that added this entry. Run from the repo root:

    make -C core build
    python3 core/match/run_match.py model:core/build/model:1750 colossus \
        --openings core/match/openings_tune.txt --offset 0 --count 20 \
        --workers 8 --out core/build/smoke-task7

**Model (1,750 nodes, seed evaluation): +2 =2 -36, score 7.5%, 95% interval 2.6% to
19.9%, about -436 Elo.**

This only checks that the engine plays whole games: 0 illegal moves, 0 crashes, no
openings replaced, no retypes, no replies taken from the best line. There was no pass
mark. Endings: 28 material adjudications, 10 checkmates, 1 threefold repetition, 1
insufficient material.

| Cost per move | Moves | Median | Mean | Max | Total |
|---|---|---|---|---|---|
| Colossus, cycles (measured) | 1,630 | 13.0M | 14.6M | 107M | 23.9G |
| Model, nodes (moves made, main and quiescence) | 1,642 | 1,750 | 1,750 | 1,750 | 2.87M |

Limits of this measurement:

- 40 games: the interval is wide, and it treats the games as independent though they
  are played in pairs.
- The evaluation is material and a small centre bonus. The search is plain alpha-beta
  with quiescence over every capture, without pruning or reductions.
- The model has no 6502 cycle cost yet. 1,750 nodes equals Colossus's time only if a
  node costs the 8,000 cycles the design aims for.
- 70% of games ended by adjudication, not on the board.
