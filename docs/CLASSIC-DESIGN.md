# Caïssa Classic: design

2026-12-28. This takes the place of the approach in [CAISSA-CLASSIC-PLAN.md](CAISSA-CLASSIC-PLAN.md), which began from a hand-set baseline. Its notes on where the network sits in the 6502 code (section 2) still hold.

## Why

Thorsten Czub's tournament The Final Frontier asks whether chess programming has come far enough to overtake Ed Schröder's Mephisto Nigel Short on comparable hardware: a 6502 at about 5 MHz, 64 KB of ROM and 8 KB of RAM, 40 moves in 2 hours. He doubts that a neural network belongs in that comparison. Classic is Caïssa without one.

**Goals**

1. A build of the engine whose evaluation is a traditional one: terms that a person can name, with fixed weights.
2. The strongest play that we can reach at 5 MHz and 3 minutes a move, within 8 KB of working memory.
3. A measured score against the Nigel Short, before Thorsten plays his first game.
4. The disk of `make tournament` with Classic on it.

**Not goals**: replacing the network, which stays the default, byte for byte; a new search; strength at 15 seconds on a stock C64, which is reported and decides nothing; a Classic build of the Plus/4 or of `examples/chess`.

**What would make it a failure**, even if it plays well: anything of a network in it or in how its weights were found; or a claim about memory or strength that a careful reader can take apart.

## Rules that it keeps

- **No network anywhere.** No network code or data in the image. Weights are fitted only to games that Classic's own evaluations played against themselves, with their results and their own search scores. No position, score or game of the network, of Stockfish or of another program goes into the fit. The chain begins with the weights of commit `3717881`, which come from a hand-set evaluation (material and a bonus for the centre) through three rounds of its own games.
- **The opening book too.** The present book was made by the network (`tools/train/make_book.py` plays `build/curve/model`), so Classic does not get it. After stage 3 the same tool makes one with the final model of Classic. It is checked as the present one is, and it is no larger.
- **Opponents may measure, not teach.** Matches against the network, the Nigel Short and others tell how strong Classic is. The choice between two versions of Classic is made in matches between those two.
- **No tuning for one opponent.** Classic is to beat all of them. At the end of each stage it plays every opponent that there is at equal time, on openings that no fit or SPRT has used. Where it does worst, the reason is looked for in its chess, and a remedy stays only if it wins between two versions of Classic.
- The search was developed with the network in place, and some of its constants (`DELTA`, `MARGIN`) were set by it. They are measured again with Classic, see stage 2. That the search has this history is said in the documents.
- **8 KB**: 4 KB of working memory (`WORK`) and the 4 KB table. The zero page (at most 96 bytes), the processor's stack, the parameter block and the code that changes itself in the image, and what the host needs (screen, list of moves) come on top. The operator guide lists each with its size. The image is loaded into RAM and patches itself, so it is not called ROM code.

## Approaches

| | | |
|---|---|---|
| **A, picked** | Revive the evaluation of `3717881`, tune it for the search of today, test new terms one at a time | Its terms, fitter, tests and a timed 6502 kernel exist. It lost by only 14 Elo to the first network at equal cycles. Needs a pawn cache in working memory |
| B | Begin with the hand-set baseline of the plan and earn every term | Cleanest history, but repeats three rounds that are done |
| C | Few terms, the most positions a second | Smallest; at 3 minutes and 5 MHz probably the weakest |

All decisions about the evaluation are made in the C model, where a match costs minutes. The port to the 6502 is done once, when the terms and weights are fixed.

## Where it starts

`git show 3717881:core/model/eval_hand.c`: material and piece-square tables with a middlegame and an endgame weight, blended by a phase of 16 steps; passed, isolated and doubled pawns, cached by a pawn key; bishop pair; rooks on open and half-open files; pawns before the king; mobility of knights, bishops and rooks. 435 features, two weights each.

The kernel `6502/timing/hand.s` (at `f65efd0~1`) measured, with documented opcodes only: 2,046 bytes of code, 5,627 of tables, 468 of working memory, 94 cycles an update, 1,872 an evaluation, 2,058 a position for both. The first network took 1,913.

Classic is expected to begin 100 Elo or more behind the Caïssa of today. This is an estimate, and two things in it are weak. The network has gained roughly 100 Elo since that contest by better weights and response curves, measured at other limits. And the contest took 5,600 cycles a position for all that is not evaluation, which was a target: the finished engine needs about 3,400 with the network's part in it. So a dear evaluation costs a larger share of the positions now than it did then. Stage 1 measures the distance.

## Stage 0: the Nigel Short as an opponent

**The Mephisto MM V comes first**, by the user's decision: there is no ROM of the Nigel Short that its owners have released, and the MM V is by the same author, with the same class of processor at the same 4.9152 MHz and 8 KB of RAM. What follows holds for it, too, with its own ROM and memory map; it takes the place of the Nigel Short in stage 5 as well if there is still no ROM by then.

It is there: `tools/match/mm5.c` and `mm5.py`, the engines `mm5:tournament` and `mm5:SECONDS`, its ROM in the directory `MM5_ROM`. In ten games, four of them at 40 moves in 2 hours, everything that its display showed was the same as in MAME, at most 6 cycles apart (`tools/match/mame_mm5.py`). Its library of openings is off. It has no switch for thinking on the opponent's time, but in the simulator it gets no such time, only that of the moves on its board, about 2 seconds a move.

The first reading, with the network: 90.5% (83.2% to 94.8%) in 100 games at 40 moves in 2 hours, both processors at about 4.9 MHz. The conditions are in [RESULTS.md](RESULTS.md#against-a-chess-computer-the-mephisto-mm-v). Classic is measured against the same.

First, because it says how far there is to go, and because it needs nothing of Classic.

- Its hardware is small: a 65C02 at 4.9152 MHz, 8 KB of RAM, 64 KB of ROM, a text display, 64 squares to press, 8 keys, a timer interrupt every 8,192 cycles. MAME has it as `nshort` (`src/mame/hegenerglaser/milano.cpp`), marked as working.
- `tools/match/nigelshort.c` and `.py` run the original ROM in a simulator of our own, as `chesscard.c` does for The Final ChessCard: it presses squares and keys, and reads moves from the display or the lamps. `g65sc02.h` gets the instructions that this 65C02 has and the ChessCard's has not (`RMB`, `SMB`, `BBR`, `BBS`).
- **The ROM is not ours and stays out of the repository.** The user provides it; `NIGELSHORT_ROM` names a directory, and the file is found by its SHA-1, `3f55cc1c55dae8818b7e9384b6b8d43dc4f0a1af`. Without it the tests are skipped and say so.
- **Checked against MAME**: ten games with the same moves given to both; each move, and the time it took, must be the same. MAME is not a real machine, and the results say that.
- Cost is time: its cycles at 4.9152 MHz, against ours at the rate of the match.

First reading: today's Caïssa with its network, at 5 MHz (`:hz:`), against the Nigel Short at its level of 40 moves in 2 hours, 50 openings with both colours. Book and permanent brain off on both sides, as far as the machine can switch them off; what it cannot is said beside the result. Classic has no 6502 image yet, so its first reading comes after stage 1: the C model on the same openings, with a limit in positions that follows from its estimated cycles, and said to be an estimate. Neither reading decides anything.

**If there is no ROM** the rest goes on without this stage, and The Final ChessCard, which has the same class of processor, is the outside opponent.

## Stage 1: the evaluation back in the model

- `EVAL=curve` (default) or `EVAL=classic`, chosen when it is built; another value is an error. Each has its own directory under `build/`. `EVAL=classic` with a target that is made of the network only (release, Plus/4, the sim6502 suites) fails with one line.
- `model/eval_classic.c`, `model/classic_weights.h`, `tools/train/fit_classic.py`, and `model features`, from `3717881`, adapted to what has changed since: the hash keys and the bare king, which `search.c` judges itself now.
- `tests/test_eval.c` runs for both. For Classic, a second computation of the score straight from the board, which shares no code with `eval_classic.c`.

Done when: all C tests, also with the sanitizers, pass for both; the image of the network is the same byte for byte; and one match of 2,000 games says how far Classic is behind the network at equal cycles.

**The kernel first.** Before that match `hand.s` and `run_timing.c` come back from `f65efd0~1` and are measured with the search of today, in the memory that Classic will have: 447 bytes, which is a hard limit, but for up to 32 bytes that `STORAGE_MOVES` may give. The kernel's cache has entries of 7 bytes and needs 20 bytes beside it: 32 entries take 244 bytes, 64 take 468. The faster one that fits is taken, in the model too, and stays. All limits in positions after this rest on it.

**A look at the result.** If Classic is more than 150 Elo behind, approach C is played as a candidate before stage 2: material, squares and pawns alone. The better one goes on.

**What came out** (2026-12-28, in [RESULTS.md](RESULTS.md)): 202 Elo behind the network at 14 million cycles a move, 207 at 900 million, and 186 ahead of the Mephisto MM V (+109 to +264, from 100 games). The long match decides: it is more than 150, so approach C is played next. The pawn cache has 64 entries, 468 bytes: 2,016 cycles a position against 2,044 with 32. It takes 11 moves from `STORAGE_MOVES` at the port. The limits in positions rest on 4,623 cycles a position at the short time and 4,809 at the long one, over all 200 positions of `tests/positions.txt`. Openings 0 to 999 of `openings_selfplay.txt` are used.

**Approach C lost** (2026-12-29). Material, squares and pawns alone, with the average of the other terms added, played the full evaluation, 2,000 games each, openings 1000 to 1999 of `openings_selfplay.txt`. Its cost was put too low on purpose, as if nothing but the updates took time: 4,575 positions against 3,006 at 14 million cycles, 282,000 against 187,153 at 900 million. It scored 49.9% and 35.5%, -104 Elo at the long time. The full evaluation goes on.

## Stage 2: tune it for the search of today

1. **Weights.** Rounds of 120,000 games of the best Classic so far, at about 4,000 positions a move, as the last network had. The target is 0.4 of the result and 0.6 of its own search score: for the network that share was better than the older 0.7 and 0.3. Positions with a bare king are left out. The next round is played by the weights that were accepted; it ends when a round is not accepted.
2. **Search constants.** `DELTA` from the statistics of Classic by the rule in `search.c`; `MARGIN` with two or three candidates. They go into the header of the evaluation, so the network keeps its own.

**How a change is accepted.** SPRT [0, 10] Elo at equal cycles, at most 8,000 games on `openings_selfplay.txt`; undecided is a rejection. Costs in cycles come from the kernel `hand.s`, extended for a new term, before the match. The limits, in positions, follow from 14 million cycles a move.

**What counts is the long time.** At the end of stages 2 and 3 the accepted version plays the one before that stage once more at 900 million cycles a move, 2,000 games of the model fixed in advance, on openings that no fit or SPRT has used. They come from `openings_classic.txt`, since an SPRT may use all of `openings_selfplay.txt`. If its score is under 50% there, the changes of that stage are played one by one at that limit, and those that lose are taken out. One game of the model at that limit takes about 7 seconds of one core here, so such a match takes well under an hour on one of our machines for long matches.

**What came out** (2026-12-29). Only new weights were accepted. All of these are matches between two versions of Classic, by the rule above, at 3,006 positions a move unless something else is said:

| Change | Won, drawn, lost | Elo | |
|---|---|---|---|
| Weights, round 1 | 290, 116, 200 | +52 | accepted; a match that ends so early flatters |
| Weights, round 2 | 1,757, 843, 1,614 | +12 | accepted |
| Weights, round 3 | 3,172, 1,509, 3,143 | +1 | rejected, which ended the rounds |
| No costly terms where the window is 100 away, 3,159 positions | 3,186, 1,707, 3,107 | +3 | undecided after 8,000 games: rejected |
| The same with 50, 3,225 positions | 2,109, 1,019, 1,954 | +11 | accepted, but at a cost put too low, see below |
| The same with 50, 3,150 positions | 1,192, 640, 1,230 | -4 | rejected |
| `DELTA` 200, 370, 400, 580 for pawn, knight, bishop, rook | 3,076, 1,585, 3,047 | +1 | rejected |
| `MARGIN` 0.75 times | 3,258, 1,638, 3,104 | +7 | undecided after 8,000 games: rejected |
| `MARGIN` 1.25 times | 939, 491, 986 | -7 | rejected |

- **The shortcut past the costly terms** was accepted at first. Then the code of the kernel showed that its sums leave out the least mobility of each knight, bishop and rook, which has to be put back before they can be compared with a window. With that counted by hand, not measured, a position costs about 4,400 cycles and not 4,310, and at that limit the shortcut lost. The second verdict counts, and the code is out.
- `DELTA` and `MARGIN` stay as they are for both evaluations, so they did not move into headers.
- Each round was fitted to 120,000 games of the best version before it, at 4,000 positions a move, with the seeds 2026122900 to 2026122919 for round 1, 2026123000 to 2026123019 for round 2 and 2026123100 to 2026123119 for round 3.
- The fitter now holds the unit of the weights: without that they grew from round to round, until the sums no longer fitted.

**The long match** against the version before this stage: 65.95%, +115 Elo in 2,000 games at 900 million cycles, so nothing is taken out. Against the network Classic is now 147 Elo behind there, before it was 207. All matches, with those against the other programs, are in [RESULTS.md](RESULTS.md#without-the-network-classic). **The worst is Quirkafleeg, 35%, then LEO, 42%**, both at 15 seconds a move: stage 3 begins with a look at those losses.

## Stage 3: new knowledge, one term at a time

Three things were changed before it began (2026-12-29), with the user's agreement. The order comes from a look at the games of stage 2, and with it came new ideas: space, pieces that a pawn attacks, and piece-square tables by the wings of the kings. Every term gets its one try, so three rejections in a row do not end the stage. And the kernel gets code only for a term that was accepted: a match is played at an estimated cost, and again if the measured one is higher. An attack on the king was tried three times in the old engine without a gain, at 4 half-moves; the search is deeper now, so it gets one more try and no more.

**A cheaper evaluation**, without the costly terms where material and squares alone are outside the window by more than a margin, was tried and rejected in stage 2.

**The look at the losses.** Stockfish 19 judged the 80,013 positions of the 700 games against the seven programs, 20,000 nodes each. That told where to look; no weight comes from it. Classic makes 6.0 serious mistakes a game against Quirkafleeg, which makes 5.6, and 6.1 against LEO, which makes 5.6. Of those mistakes about 26% are played differently in a second search of 3,000 positions, and about 65% with 30,000: most of what is missing is depth. All the terms that were thought of explain 19% of the error of the evaluation in the middlegame and 11% in the endgame.

**What came out** (2026-12-29). Matches between two versions of Classic, by the rule of stage 2, each term against the best version before it and at the positions that its cost leaves:

| Term | Positions | Won, drawn, lost | Elo | |
|---|---|---|---|---|
| A bonus for the move | 2,987 : 3,006 | 1,154, 509, 1,031 | +16 | accepted |
| A second set of piece-square tables for kings on two wings | 2,924 : 2,987 | 688, 260, 580 | +25 | accepted, but at a cost put too low |
| The same at the measured cost | 2,899 : 2,987 | 1,311, 558, 1,183 | +15 | accepted; this one counts |
| Backward pawns | 2,887 : 2,924 | 1,150, 636, 1,188 | -4 | rejected |
| Space | 2,899 : 2,924 | 1,851, 964, 1,865 | -1 | rejected |
| Pieces that a pawn attacks | 2,806 : 2,924 | 660, 263, 555 | +25 | accepted |
| Knights on outposts | 2,750 : 2,806 | 1,031, 525, 1,076 | -6 | rejected |
| Bishops on outposts | 2,745 : 2,806 | 1,304, 677, 1,339 | -4 | rejected |
| Passed pawns that are blocked | 2,750 : 2,806 | 2,401, 1,177, 2,398 | 0 | rejected |
| The distance of both kings to a passed pawn | 2,734 : 2,806 | 3,204, 1,582, 3,010 | +9 | accepted |
| Passed pawns that are protected | 2,723 : 2,734 | 3,213, 1,685, 3,102 | +5 | undecided after 8,000 games: rejected |
| A rook behind a passed pawn | 2,681 : 2,734 | 716, 440, 768 | -9 | rejected |
| Queen mobility | 2,512 : 2,734 | 324, 191, 393 | -26 | rejected |
| Attack on the squares about the king | 2,489 : 2,734 | 610, 370, 666 | -12 | rejected |
| Weights, round 1 | 2,775 each | 817, 376, 707 | +20 | accepted |
| Weights, round 2 | 2,775 each | 1,162, 597, 1,041 | +15 | accepted |
| Weights, round 3 | 2,775 each | 1,208, 716, 1,242 | -4 | rejected, which ended the rounds |

- The Elo of a match that ended early flatters, and those of the table do not add up. The long match against the version before this stage was won clearly, so nothing is taken out. **Its score and those against the network and the other programs are held back until Thorsten Czub's tournament has been played**, so as not to spoil it; then they go into [RESULTS.md](RESULTS.md).
- **The look at the losses once more**, at the new games: about 24% of the serious mistakes against Quirkafleeg and LEO are played differently in a second search of 3,000 positions, and about 65% with 30,000, as before; with 300,000 it is about 81%. More terms would explain 12% of the error in the middlegame, less than before, and 15% in the endgame, more than before. What is missing most is depth, so the search comes next.
- **824 features, two weights each.** The unit of the weights had to shrink, a queen from 1,300 to 1,200, so that every sum stays under 16,384.
- **Cost, measured with the final weights**: the evaluation takes 2,384 cycles a position, before it was 1,996, and 2,441 at the long time, before it was 2,042. So a position costs 5,011 cycles at the short time and 5,208 at the long one, and Classic gets 2,775 positions for the 13.9 million cycles of the short time and 172,821 for 900 million.
- **Memory**: an entry of the pawn cache is 9 bytes now, for it also names the files with a passed pawn from the fourth rank on. There are 32 entries, not 64: with the 20 bytes of the kernel and 15 of its state 323 of 447 bytes. The second set of tables takes no room, since it lies in the half of the 0x88 board that is off the board. All of it is made anew when a king changes wing, 0.043 times a position.
- **Openings used** by the long matches: `openings_classic2.txt`, 0 to 999 against the version before, 1000 to 1499 against the network, 1500 to 1849 against the seven programs. 1850 to 1999 are unused, there and in `openings_classic.txt`.
- Each round was fitted to 120,000 games of the best version before it, at 4,000 positions a move. Seeds: 2027010100 to 2027010139 for round 1, 2027010200 to 2027010219 for round 2, 2027010300 to 2027010319 for round 3.
- **A fault was found in round 1**: four of its 20 processes never came back. Two pawn structures can have the same key, and the model then looked without end for a passed pawn that was not there. The code for the 6502 cannot do that, for it takes the rank from the pawns themselves. The search for the pawn has an end now, a test has two such structures, and the games of the four were replaced with new seeds.

## Stage 4: the port

- `src/eval_classic.s` takes the place of `eval.s`, and `gen_tables.c` makes the tables of the chosen evaluation. What `position.s`, `search.s` and `bareking.s` do for the network (rows, deferred updates, the log of overflows) stays in the network's build only, by macros at assembly time. No test at run time chooses between the two.
- **Room.** The network's sums, log and marks leave 400 bytes of working memory; 47 more are free. The pawn cache has 32 entries of 9 bytes since stage 3. Code that does not fit into the 14,336 bytes for code goes into the 8,192 for the evaluation, of which the tables need 6,055 since stage 3, with 512 more for the keys of the pawns. The code of the evaluation has 2,516 bytes, so tables and code together do not fit there. Addresses and limits of the image stay as they are, so the hosts and placers work without a change.
- **The same checks as for the network**: `shadow` for each routine, `core_sim --compare` for whole searches, `test-exact`, `test-place`, coverage with its limits, faults planted to show that they are found. Move, score, positions and depth must equal the model's.
- `make image EVAL=classic` goes to `build/classic/6502`. A test looks through that image and its map for the network's weights, tables and code, and checks that the book is Classic's own.

Done when the checks pass and the cycles a position are within 5% of the estimate. If they are not, the limits of stages 2 and 3 were wrong: the long match of each stage is played again with the measured cost, and a term that now loses is taken out.

**What came out** (2026-12-29). All but `make coverage`, which does not count `eval_classic.s`, is done. Classic has a book of its own, and `EVAL=classic python3 tests/places.py` passes. `EVAL=classic python3 tests/exact.py` finds no difference from the model in 1,200 positions with each size of the table.

- **Cost**: 4,831 cycles a position in searches of 2,775 positions and 5,025 in those of 172,821, over the 200 positions of `tests/positions.txt`, against the 5,011 and 5,208 of the estimate: 3.6% and 3.5% less. The limits of stages 2 and 3 stand.
- **What is kept for each ply** are the two sums, 4 bytes, so taking a move back does not touch them, and a king who goes back to his wing finds them as they were. The pawns and the number of officers are kept once, changed with the move and changed back.
- **Room**: the tables have 6,243 bytes with the vectors and 194 zeros. These stand for whatever a ray meets that is no piece: the engine has the numbers of slots and `EDGE` where the kernel of stage 2 had a code. The key of the pawns takes its numbers from the hash keys of the position, so there is no table for it. 1,888 bytes of code lie behind the tables, which leaves 61 free, and 348 are free before the fixed tables. In the working memory the pawn cache, the sums and what else is kept by ply take the two pages of the network's sums, 32 bytes of the cache some of the 47 that were free.
- **An estimate in place of most evaluations** (2026-12-30). In a null window the two sums, blended by the number of officers, with the tempo and with what the pieces, pawns and kings came to one ply before, say whether a score is out of reach. If it is at least 60 away from every limit that the search compares it with at that depth, the estimate is the score. What is carried from ply to ply is one signed byte in units of 2, 33 bytes in all, for which the list of moves gave up 17 entries: 431 in place of 448. Another evaluation with the same intent was rejected in stage 2; it did not know the ply before.
- **Tuned by games** (2026-12-31). A fit makes the weights good at foretelling a result, not at winning, and it does not see the constants of the search. So 51 numbers were tuned together by SPSA, in 240,000 pairs of games of Classic against itself at 12,000 positions a move: material, how far apart the squares of each piece are, the strength of each group of terms, `DELTA`, `MARGIN` and `ASPIRATION`. Everything else of the fit stays. `DELTA`, `MARGIN` and `ASPIRATION` are now Classic's own; the network keeps its values. It costs no cycles. By a rule set before, it went in because it won a match against the version before it.
- **Bounds for the host**: `init` and `set_fen` may take 2,000 cycles more than with the network, for they clear the pawn cache. The longest `take_back` measured took 1,549,177. The tests hold it to all other bounds.

## Stage 5: qualification and delivery

**Not against the Nigel Short for now** (2026-12-29): it is not tested before the tournament, so that the result stays a surprise. The Mephisto MM V takes its place below and in goal 3, as stage 0 provides for.

1. **Against the Nigel Short**, in the simulators: 200 games, 100 new openings with both colours, 40 moves in 2 hours for both, Caïssa at 4,926,240 cycles a second, no books, no permanent brain. The number of games and the openings are fixed before the first game. The result goes into `RESULTS.md` whatever it is. From the speed of the last long match this takes about 8 hours on one machine, 4 on both.
2. The same, 100 games, with permanent brain on both sides, if the simulator can let both think at once: Thorsten plays with it.
3. Classic against the network at the same limits, and against The Final ChessCard.
4. `make tournament EVAL=classic` makes the disk; the first screen says "CAISSA CLASSIC" and "NO NEURAL NETWORK", and the key B switches Classic's own book. `docs/TOURNAMENT.md` gets the table of the memory. The result against the Nigel Short does not stop the disk: the user sees it and decides whether Classic goes out, or back to stage 3. The mail to Thorsten waits for the user's word, as does any release.

## What is tested where

| | |
|---|---|
| the score of Classic | the second computation in `tests/test_eval.c`; colours exchanged; make and unmake against a fresh start |
| the 6502 against the model | `shadow`, `core_sim`, `exact.py` with `EVAL=classic` |
| the network is untouched | the SHA-256 of `core.bin` in the README |
| nothing of the network in Classic | a test on the image and its map |
| the Nigel Short simulator | ten games against MAME, kept as a text file of moves and times; a test that plays one from it if the ROM is there |

`test-fast` in the CI gets the C tests of both evaluations and, after stage 4, the short comparisons of Classic, in a step beside the present one.

## Order and pull requests

One each for stage 0, 1, 2 with 3, 4, and 5. Long matches run on machines set aside for them. Stage 0 waits for the ROM; stage 1 does not wait for stage 0.

Thorsten has been asked for a date and has not named one. If it leaves no time for all of this, the port comes after stage 2, and new terms go into a later version.

## Left to the builder

The layout of the tables, the order of the terms within `eval_classic.s`, how the simulator reads the display, and the numbers of games in the screens before an SPRT.
