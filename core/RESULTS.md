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

## 2026-12-22: `colossus:long` is not usable

    python3 core/match/run_match.py old:400 colossus:long \
        --openings core/match/openings_tune.txt --offset 100 --count 5 \
        --workers 8 --out core/build/long

10 games (+0 =2 -8 for old Caissa), 344 Colossus moves: **median 5.0M cycles**, mean
5.8M, max 23M, no stalls. The bar was a median of 40M to 90M.

The pokes take effect and persist, but they shorten Colossus's thinking: the default
level already has `$B469` = `$B46E` = 10, and `colossus:long` sets both to 2. No other
values were tried.

So the spec's replacement check applies: beat the current full-width Caissa at its
depth 4.
