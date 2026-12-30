# Results

How strong Caïssa 1.0.0 is, and how long it takes. The programs ran in simulators that count cycles and in VICE, nothing on a real C64.

**The matches and the ratings were played by builds with the same search as 1.0.0**: the same code, tables and evaluation, byte for byte. As a check both searched the 200 positions of `tests/positions.txt` with 14 million cycles, with 14 million spent unevenly, and with 180 million: 600 searches each, and move, score, positions, depth and cycles were the same in all. No match was played again with the finished file. The matches call `search` directly; with the commands for a user interface and a hook that wants ticks, some cycles go to the hook.

## Matches

Caïssa and Colossus Chess 4.0 ran in simulators that count cycles, The Final ChessCard's own processor too, Quirkafleeg, LEO, Chess XL and Caissa 5.2 in VICE. The cycles of the screen are counted for LEO, which cannot switch it off, and for Caissa 5.2, which played with it on. The ChessCard does not depend on the screen, so against it this favours Caïssa. Intervals are 95%, by pairs of games: each opening is played with both colours. Against Colossus and Caissa 5.2 a side ahead by a rook for ten half-moves wins, without playing on; all other games were played out. In "uneven time" a move may take up to twice the usual time; the rule is in [INTEGRATION.md](INTEGRATION.md#uneven-time).

| Result | To be said beside it |
|---|---|
| **62.4%** (57.9% to 66.9%) against Quirkafleeg C64 1.4.0 at 15 s a move, 400 games, +88 Elo | With uneven time, a rule of the host. Caïssa used 3.4% less time a move. No books, no thinking on the other's time. On other openings, with 0.3% more time than Quirkafleeg, it was 60.9% |
| **67.0%** (61.6% to 72.4%) against Quirkafleeg at its tournament level, **Caïssa without a clock**, about 3 minutes a move, 200 games, +123 Elo | As above, 1.7% less time a move **in the mean only: Quirkafleeg was bound by its clock and Caïssa by none**. In 55 games Caïssa would have overstepped that clock; with all of these lost it would be 59.5% (53.3% to 65.7%), which is no bound: with a clock it would have played other moves |
| **67.5%** (61.3% to 73.7%) against Quirkafleeg at its tournament level, **both sides on the clock**, 40 moves in 2 hours, then 20 an hour, 200 games, +127 Elo | Caïssa's clock, like uneven time, is a rule of the host. No overstep on either side; Caïssa used 5.9% less time a move. The moves of the opening count among the 40: they cost Caïssa nothing and Quirkafleeg 1 to 6 s. No books, no thinking on the other's time |
| **67.9%** (63.6% to 72.2%) against LEO VIII.1 (CalcSim Chess C64 2026.9) at 15 s a move, 400 games, +130 Elo | **LEO thinks with its screen on**, which it cannot switch off and which takes about 5.5% of its cycles; ours are counted with the screen off. **Our uneven time is kept by the host**, not by the engine. Caïssa used 6.0% less time a move, about 0.5% less without LEO's 5.5%. No books, no thinking on the other's time |
| **71.5%** (65.6% to 77.4%) against LEO VIII.1 at its tournament level, **both sides on the clock**, 40 moves in 2 hours, then 20 an hour, 200 games, +160 Elo | **LEO thinks with its screen on**, as above. **Our uneven time and our clock are kept by the host**, not by the engine. No overstep on either side. Caïssa used 5.6% less time a move, 0.1% to 0.2% less without LEO's 5.5%. The moves of the opening count among the 40 and take no time. No books, no thinking on the other's time |
| **97.25%** (95.1% to 99.4%) against Colossus at its strongest, 180 s a move, 200 games, 198 million cycles a move in the mean | **With uneven time, which is a rule of the host, not in the engine**: a program has it only if it codes it. Caïssa used 7.5% less time. A move may take 393 million cycles. 123 games decided by material, among them 119 of Caïssa's 194 wins. Colossus's program hung in one opening, which was replaced |
| **95.25%** (93.4% to 97.1%) against Colossus at its default level, 400 games, 14 million cycles a move | With uneven time, as above; a move may take 26 million cycles. Caïssa used 11.1% less time, and 0.4% less without what is counted for one side only. Colossus's book and its thinking on our time were off. 261 games decided by material, among them 249 of Caïssa's 375 wins |
| **75.1%** (71.3% to 78.9%) against Chess XL 1.1.2, neural network, **its form without an REU**, no tournament clock, about 17 s a move, 400 games, +192 Elo | With uneven time, as above; a move may take 30 million cycles. Caïssa used 5.0% less time. The openings leave Chess XL's book, which cannot be switched off; no thinking on the other's time. Openings in which the match program had cut a search of Chess XL's short were played again, with the same score |
| **74.25%** (69.3% to 79.2%) against Chess XL 1.1.2, neural network, **its form without an REU, at its level of 3 minutes, no tournament clock on either side**, about 2.5 minutes a move, 200 games, +184 Elo | As above; a move of Caïssa may take 282 million cycles, 286 s, one of Chess XL ends at 180 s. Caïssa used 4.1% less time. Not a result under tournament rules. Openings in which the match program had cut a search of Chess XL's short were played again, with the same score |
| **76.6%** (73.1% to 80.2%) against Chess XL 1.1.2 **on a C64 with a 16 MB REU, Caïssa on an unexpanded one**, no tournament clock, about 17 s a move, 400 games, +206 Elo | **The hardware is unequal, in Chess XL's favour**: its table has 262,144 entries in place of 256, and it has endgame tables and a big book, but the openings leave that book. With uneven time, as above. Caïssa used 5.3% less time. One opening was void by a fault of the match program and was played again; the score with a spare one in its place is the same |
| **73.1%** (69.0% to 77.3%) against The Final ChessCard, BROM 1.5, level 15, **at equal time, without the card's time credit**, 400 games, 13.3 million cycles a move | **The card has its own 65SC02 at 5 MHz, about five times the C64's clock rate.** Caïssa used 6.5% less time; equal time holds with the screen off, with it on Caïssa would be at the card's mean or over it. The C64's program would have asked the card for about 27 s a move and not 15, see the next row. With uneven time, as above; no clock on either side, no book, no thinking on the other's time |
| **61.1%** (56.5% to 65.8%) against the same card and level **with its time credit, at UNEQUAL time in the card's favour**: 24.7 s a move for the card, 13.8 s for Caïssa, 400 games | **The card has its own 65SC02 at 5 MHz, about five times the C64's clock rate**, and 1.78 times Caïssa's time besides. Otherwise as above. The credit is what the C64 sent in MAME, but for 2 s too much, in the card's favour, in the first search of 87 games |
| **86.75%** (82.6% to 90.9%) against the same card, level 244, about 170 s a move, **at equal time, without the card's time credit**, 200 games, 161 million cycles a move | **The card has its own 65SC02 at 5 MHz, about five times the C64's clock rate.** Caïssa used 4.5% less time; equal time holds with the screen off, with it on Caïssa would be over the card's mean. Otherwise as above. **Not the product's level 244**: with the credit the C64 would have asked for about 642 s a move. That was not played |
| **98.0%** (96.5% to 99.5%) against Caissa 5.2 by Friedhelm Wrensch, which shares only the name with this engine, at 30 s a move, 200 games, +676 Elo | **Caissa 5.2 thinks with its screen on**, and that counts; ours is counted with the screen off. With uneven time, as above; a move may take 59 million cycles. Caïssa used 2.3% less time a move; without the cycles of the screen, about 5.5%, it would be about 3% more. Caissa 5.2 thinks on the other's time, but it stood still then. 106 games decided by material, among them 105 of Caïssa's 193 wins. **An earlier run is void and not counted**, by the rule that no more than 5 openings may fail: 6 did, after 109 wins, 4 draws and a loss. In 4 the match program lost a command to VICE, which is mended; in 2 the king of Caissa 5.2 was missing from its screen, for a reason not found, and neither that nor any other fault came again in this match. The copy is that of the [Internet Archive](https://archive.org/details/Caissa_1986_Dynamics_de), in which somebody left a greeting; its program code is the same in a second copy, from elsewhere |

The mean depth was 4.7 half-moves against Colossus at its default level and 7.3 at its strongest. Against Quirkafleeg Caïssa completed 4.78 half-moves and 3,678 positions a move in the mean at 15 s, 7.43 and 48,705 at about 3 minutes. Against Caissa 5.2 it was 5.47 and 8,461.

The ChessCard ran in a simulator of the card, with its own ROM, which is not in the repository. Ten games were compared with the whole cartridge in MAME: 431 of 432 moves were the same in move, score, depth and state.

### Games and settings

Sides, clocks and levels are explained in `tools/match/engines.py`, the openings are in `tools/match/openings/`. `make match` plays a match, with `--play-on` for games that are played out:

| Opponent | Won | Drawn | Lost | Caïssa | Openings |
|---|---|---|---|---|---|
| `quirkafleeg:15` | 233 | 33 | 134 | `asm:build/6502/core:14000000:uneven:0.830` | `openings_quirkafleeg.txt`, 373 to 572 |
| `quirkafleeg:tournament` | 114 | 40 | 46 | `asm:build/6502/core:177344640:uneven:0.929` | `openings_quirkafleeg.txt`, 215 to 314 |
| `quirkafleeg:tournament` | 122 | 26 | 52 | `asm:build/6502/core:177344640:uneven:0.910:clock:40/7200+20/3600` | `openings_quirkafleeg.txt`, 588 to 687 |
| `leo:15` | 248 | 47 | 105 | `asm:build/6502/core:14000000:uneven:0.843` | `openings_leo.txt`, 0 to 199 |
| `leo:tournament` | 130 | 26 | 44 | `asm:build/6502/core:177344640:uneven:0.893:clock:40/7200+20/3600` | `openings_leo.txt`, 215 to 314 |
| `colossus:strongest` | 194 | 1 | 5 | `asm:build/6502/core:201000000:uneven:0.977` | `openings_colossus.txt`, 285 to 385 without 350 |
| `colossus` | 375 | 12 | 13 | `asm:build/6502/core:14000000:uneven:0.934` | `openings_colossus.txt`, 0 to 199 |
| `chessxl:20` | 279 | 43 | 78 | `asm:build/6502/core:17000000:uneven:0.892` | `openings_chessxl.txt`, 0 to 199 |
| `chessxl:180` | 131 | 35 | 34 | `asm:build/6502/core:147000000:uneven:0.958` | `openings_chessxl.txt`, 215 to 314 |
| `chessxl:20:reu` | 279 | 55 | 66 | `asm:build/6502/core:17000000:uneven:0.882` | `openings_chessxl_reu.txt`, 0 to 199 |
| `chesscard:15:1.5` | 270 | 45 | 85 | `asm:build/6502/core:14000000:uneven:0.861` | `openings_chesscard.txt`, 0 to 199 |
| `chesscard:15:1.5:credit` | 217 | 55 | 128 | `asm:build/6502/core:14000000:uneven:0.861` | `openings_chesscard.txt`, 215 to 414 |
| `chesscard:244:1.5` | 166 | 15 | 19 | `asm:build/6502/core:177344640:uneven:0.878` | `openings_chesscard.txt`, 430 to 529 |
| `caissa52:30` | 193 | 6 | 1 | `asm:build/6502/core:32000000:uneven:0.93` | `openings_leo.txt`, 100 to 199 |

## Against a chess computer: the Mephisto MM V

**90.5%** (83.2% to 94.8%), 88 won, 5 drawn, 7 lost, 100 games, +392 Elo (+278 to +505), against the Mephisto MM V with ROM v5.1 at its tournament level, 40 moves in 2 hours. **This is no result for a C64**: Caïssa's processor ran at 4,926,240 cycles a second, five times the C64's rate, to be level with the 65C02 of the MM V at 4,915,200. The number of games, the settings and the openings were fixed before the first game. To be said beside it:

- **The MM V did not keep to its own 2 hours.** At its first control it was over in 38 of 65 games, by 2.1 minutes in the median and 3.3 at the most; with the second control, 41 of the 100 games have an overstep. None was scored as a loss. Caïssa never overstepped. The moves of the opening count among the 40 and take no time.
- The MM V used more time: 186.6 s a move in the mean, Caïssa 156.3 s, 16% less.
- **Caïssa's uneven time and its clock are kept by the host**, not by the engine, and its cycles are counted with the screen off.
- No books. The MM V cannot switch off its thinking on the other's time, but in the simulator it gets only the time in which the moves are entered, about 2 seconds a move. Caïssa did not think on the other's time. With a person at the board the MM V would have more.
- A side ahead by a rook for ten half-moves won, without playing on: 72 games ended so, among them 65 of Caïssa's 88 wins and all 7 that it lost.
- **The MM V ran in a simulator**, with its own ROM, which is not in the repository. Ten games were compared with MAME, not with a real machine: everything that the display showed was the same, at most 6 cycles apart.

The sides were `asm:build/6502/core:886723200:uneven:0.87:clock:40/7200+40/7200:hz:4926240` and `mm5:tournament`, the openings `openings_mm5.txt`, 0 to 49, each with both colours. No game was void, and no move was illegal.

## Without the network: Classic

[Caïssa Classic](CLASSIC-DESIGN.md) has terms with names and fixed weights in place of the network. **These are readings of the model in C, not of an engine on a 6502**. They were played before there was a 6502 image of it. All of this is the Classic of commit `e612694`, before stage 3 of its design, with 64 entries in its pawn cache.

### With weights for the search of today

| Against | Limit a move | Games | Won, drawn, lost | Score | Elo |
|---|---|---|---|---|---|
| Classic before the new weights | 900 million cycles: 187,153 positions each | 2,000 | 1,106, 426, 468 | 65.95% (63.8 to 68.0) | +115 (+99 to +131) |
| the network | 900 million cycles: 187,153 positions, the network 242,007 | 1,000 | 226, 149, 625 | 30.05% (27.3 to 33.0) | -147 (-170 to -123) |
| the Mephisto MM V, tournament level | 770 million cycles: 160,096 positions | 100 | 71, 11, 18 | 76.5% (67.3 to 83.7) | +205 (+125 to +285) |
| The Final ChessCard, BROM 1.5, level 15 | 2,960 positions | 100 | 47, 16, 37 | 55.0% (45.2 to 64.4) | +35 (-33 to +103) |
| Colossus Chess 4.0, default level | 2,900 positions | 100 | 85, 5, 10 | 87.5% (79.6 to 92.6) | +338 (+237 to +439) |
| Quirkafleeg 1.4.0, 15 s a move | 2,760 positions | 100 | 32, 6, 62 | 35.0% (26.4 to 44.8) | -108 (-178 to -37) |
| LEO VIII.1, 15 s a move | 2,690 positions | 100 | 33, 18, 49 | 42.0% (32.8 to 51.8) | -56 (-125 to +12) |
| Chess XL 1.1.2 without an REU, level of 20 s | 3,560 positions | 100 | 51, 8, 41 | 55.0% (45.2 to 64.4) | +35 (-33 to +103) |
| Caissa 5.2, 30 s a move | 6,190 positions | 100 | 96, 4, 0 | 98.0% (93.0 to 99.5) | +676 (+449 to +903) |

2026-12-29. **At the short time it loses to Quirkafleeg**; against LEO, The Final ChessCard and Chess XL 100 games do not say who is stronger. To be said beside it:

- The limits rest on the estimated cost of a position that is described below, 4,623 cycles at the short time. In the six matches at the short time Classic was given about 4% less than the known mean of its opponent, from earlier matches, after the cycles of the screen (LEO, Caissa 5.2, 5.5%) and about a tenth that is counted for Colossus alone. In million cycles a move, what the opponent took being all that was counted, so with the screen and that tenth:

  | | Classic, estimated | The opponent |
  |---|---|---|
  | The Final ChessCard, with its own processor at 5 MHz | 13.7 | 15.0 |
  | Colossus | 13.4 | 15.3, without the tenth about 13.8 |
  | Quirkafleeg | 12.8 | 13.4 |
  | LEO | 12.4 | 14.0, without the screen about 13.3 |
  | Chess XL | 16.5 | 17.7 |
  | Caissa 5.2 | 28.6 | 31.5, without the screen about 29.8 |

- The MM V took 186.2 s a move in the mean, more than the 180 s of its level, and was not scored as a loss for it. Classic had 156 s, 16% less.
- The intervals here and in the table of the first readings are 95% by single games, not by pairs as at the top of this page. By pairs they are a little narrower, and no conclusion changes.
- Every move of Classic had the same number of positions. The scores of the network at the top of this page were made with uneven time, so the two are not to be compared one to one.
- The rule for a side ahead by a rook held in all of them, also where the network's match was played out: it ended 50 to 69 of each 100 games against another program.
- The openings are `openings_classic.txt`, which no fit and no SPRT has used: 0 to 999, 1000 to 1499, 1500 to 1549, The Final ChessCard from 1550, Quirkafleeg from 1600, LEO from 1650, Chess XL from 1700, Colossus from 1750 and Caissa 5.2 from 1800, 50 each. They were not chosen to leave the book of Chess XL, as those of its own matches were; 18 of its 4,805 moves took less than 0.4 million cycles.
- The number of games and the settings were fixed before the first game. No game was void, no opening was replaced and no move was illegal. One opening against each of the six was played beforehand as a trial, from `openings_selfplay.txt`, and is not counted.
- One change to the plan, made before these matches: 1,000 games against the network in place of 2,000, so that enough unused openings were left for the opponents.

What was tried for this version, and what was rejected, is in [CLASSIC-DESIGN.md](CLASSIC-DESIGN.md).

### First readings, with the old weights

| Against | Limit a move | Games | Won, drawn, lost | Score | Elo |
|---|---|---|---|---|---|
| the network | 13.9 million cycles: 3,006 positions, the network 4,082 | 2,000 | 396, 159, 1,445 | 23.8% (22.0 to 25.7) | -202 (-220 to -184) |
| the network | 900 million cycles: 187,153 positions, the network 242,007 | 2,000 | 333, 264, 1,403 | 23.3% (21.5 to 25.2) | -207 (-225 to -189) |
| the Mephisto MM V, tournament level | 770 million cycles: 160,096 positions | 100 | 69, 11, 20 | 74.5% (65.2 to 82.0) | +186 (+109 to +264) |

To be said beside it:

- **The speed of Classic is an estimate**, the sum of two measurements over the 200 positions of `tests/positions.txt`. The engine with its network was run in the simulator with its cycles counted by address, and those of the network's code were taken away. The evaluation of Classic is written for the 6502 and was timed by itself in the searches of the model, by `build/classic/timing-64`. The count by address was made with a changed copy of `core_sim` that is not in the repository. In cycles a position:

  | Positions a search | Engine with its network | of it the network | Evaluation of Classic | Classic |
  |---|---|---|---|---|
  | 4,100 | 3,405 | 797 | 2,016 | 4,623 |
  | 150,000 | 3,719 | 962 | 2,052 | 4,809 |

- Every move had the same number of positions: no uneven time, no clock. No books, and nobody thought on the other's time, but for what is said of the MM V above.
- The limit against the MM V is the mean of what the network took a move against it, 156 s at 4,926,240 cycles a second. The MM V took 184.8 s in the mean, more than the 180 s of its level, and was not scored as a loss for it; Classic had 15% less.
- The rule for a side ahead by a rook held in all three; it ended 61 of the 100 games against the MM V.
- **The two long matches were played again, and only the last run of each counts.** Nothing in Classic was changed in between. The earlier runs, in wins, draws and losses:
  - Against the network, 282, 253, 1,465, and against the MM V, 65, 9, 26: with 199,468 and 170,631 positions for Classic and 251,959 for the network. The cycles a position had been measured on 20 positions that are cheaper than the rest. Before that, a match against the MM V stopped after 78 games at 48, 7, 23: the MM V showed an error of itself, `Err1`, which the simulator did not know. MAME's machine shows it at the same cycle, and goes on after the key CL as the simulator does now.
  - Against the MM V, 69, 12, 19, with the right limit: one opening had been replaced, because the simulator could not read into what the MM V promotes in a mate that it has announced. That takes out only games that the MM V is winning. The piece is now read from the machine's own board.

The openings are `openings_selfplay.txt`, 0 to 999, and `openings_mm5.txt`, 0 to 49, each with both colours. The number of games and the settings were fixed before the first game of each run. In the runs that count no game was void, no opening was replaced and no move was illegal.

## Rating

| Rating | To be said beside it |
|---|---|
| **At 3 minutes a move on a C64: between about 2160 and 2300**, 400 games, 174 and 177 s a move in the mean: 80.0% against Stockfish's level 4 (1923), 63.7% against level 5 (2204) | **Always with the time a move, and on the scale of Stockfish's levels as its makers measured them: no FIDE rating, none among people.** Stockfish had the clock of that measurement, 120 s + 1 s a game, so the times are not equal. The two levels disagree (p = 0.0007), so the range is the result; the lower one alone has 2114 to 2225. The scale is good to about 100. With uneven time; a move may take 323 s. Seconds with the screen off; with it on 7 to 9% more |
| **At 14 million cycles (14 s) a move: between about 1780 and 1890**, 400 games: 55.5% against level 3 (1742), 45.2% against level 4 (1923) | 13.94 million against level 3 and 14.04 million against level 4. The same scale and reservations; the levels disagree here too (p = 0.001) |
| Colossus at its default level, on the same scale: about 1530 (1479 to 1578), 200 games | 10 s a move, 15 million cycles in the mean, without its book |

Stockfish 19, `Skill Level` as said, 1 thread, 16 MB, no book. All games were played out. `tools/match/rating.py` works out the number. The openings are `openings_levels.txt` and `openings_tournament.txt`, 100 for each level of Caïssa's and 50 for each of Colossus's.

**Do not add these numbers up.** By the ratings Caïssa is 307 Elo (247 to 367) above Colossus at 14 million cycles a move, by the direct match 521 (460 to 610). For who beats whom the direct match is the better evidence.

## Parts of the engine

- **Uneven time**: +24 Elo (+10 to +38) in 2,000 games against the same engine with even time, from `openings_uneven.txt`. The rule is the host's, not in the engine.
- **Thinking on the other's time** (pondering), at 14 million cycles a move against the same engine without it, which did not think on the other's time either. In the simulator only: the engine had no command for it when these games were played. 1,000 games each, the two matches from different openings of `openings_selfplay.txt`, both sides with uneven time:

  | | Games | Won, drawn, lost | Score | Elo |
  |---|---|---|---|---|
  | it searches the position in which the other is to move | 1,000 | 465, 227, 308 | 57.9% (55.2 to 60.5) | +55 (+36 to +74) |
  | it guesses the other's move and searches its answer | 1,000 | 539, 223, 238 | 65.1% (62.6 to 67.5) | +108 (+89 to +127) |

  The guess was right in 72% of the moves with pondering. On its own time the pondering side took 1.6% less than the other in the first match and 1.7% less in the second; what it thought on the other's time is not in that. An earlier match with guesses, on other openings, gave +131 Elo (+112 to +150) but does not count: the pondering side had 0.08% more time of its own there.
- **The opening book**: no measurable gain or loss, -4 Elo (-11 to +2), 32,000 games, in the C model against itself at 4,100 positions a move. The time that it saves in the first moves is not counted. `tools/train/make_book.py` makes it, from the engine's own play and no other source.
- **The evaluation** was trained on 20,212,426 positions of the engine's own games, with `tools/train/fit_curve.py`. The command is at the head of `model/curve_weights.h`.

## How soon it answers

Measured in the simulator that counts cycles, without interrupts and screen. These are the most found, not bounds.

**From `move_now` to the event `BESTMOVE`.** An interrupt gives the order at a random cycle of `hint` with `depth` 32, 24 orders for each position and setting:

| Positions | Orders | Cycles |
|---|---|---|
| from games | 9,600 | 50,261 |
| from games, the book in use | 9,600 | 64,383 |
| rare opening lines, crowded, with and without the book | 13,824 | 108,178 and 94,049 |
| made so that the first legal move comes late | 4,320 | 340,144 |

**From an order in the first instruction of the bare `search` to its return**, before a legal move is known:

| Position | Cycles |
|---|---|
| `2bQrB2/QB3r1P/Pq5P/1Pq2Rk1/3NR3/2nKn2b/pppppp1p/1BBN2N1 b - - 0 1`, valid, double check, one legal move | 272,517 |
| `Nq1R1N1R/2q1BPK1/1q5B/bn1n1rB1/p3qB1r/1nPkB3/QPp2P2/1n2bbB1 b - - 0 1`, valid | 108,261 |
| `1n1q1b1b/P1PRP1P1/2NQp3/n1bQrQ2/1Q1b3R/1pQN1pB1/4K1kp/2n1brB1 w - - 0 1`, three checkers, reached by no game | 311,117 |

Once a legal move is known a search ends at most 100,000 cycles after the order; `core_sim` checks this.

**`play`** took at most 122,639, and 69,160 in positions from games. `go` took 53,700 more than the bare `search`, for the move and the state after it.

**The ticks** made a search 5.7% longer with a callback that returns at once and 8.5% longer with such a hook, in 30 positions of 500 nodes; up to 14% in a tiny one.
