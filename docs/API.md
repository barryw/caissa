# The interface

Every call, every field and every number. [INTEGRATION.md](INTEGRATION.md) shows how they work together. The contract in the sources is `src/game.s` for the commands and `src/api.s` for the bare core.

In assembly an address is `caissa_` and the name in small letters, `caissa_go`, and a number is `CAISSA_` and the name in capitals, `CAISSA_BAD_MOVE`. An event has `CAISSA_EVENT_` before it. The header for C was tried with llvm-mos and no other compiler. There a call is a function, `caissa_go()`, a field is `CAISSA->depth`, and the numbers have the same names. In BASIC add the place of a call to 8192, the usual BASE, and that of a field to 8256.

## Rules for every call

- **How**: `JSR` to BASE plus the entry. The input lies in [the parameter block](#the-parameter-block). It is no parameter in a register.
- **Zero page**: while a call runs, the 89 bytes from `$02` to `$5A` belong to the engine. It gives them back as they were. In every event but the tick they are yours, too.
- **Stack**: 48 bytes at most, with the return address of your `JSR`. What your hook and interrupts need comes on top.
- **I** is never changed, and interrupts are never blocked. **D** may be set when you call.
- **While a call runs**, an interrupt may call `move_now`, `cancel`, `reply` and `stop`. The hook may call these but `stop`, and `write_text` and `read_text`. Any other command answers `BUSY` and does nothing. A call of the bare core is not protected in this way: do not do it.
- **Reading the block** while a call runs: only what [a search reports](#what-a-search-reports), and in an event what that event says.

## Commands

They send events to your hook, and they know when a game is over. They return the status in A, with Z set if it is 0. X, Y, C and V hold anything, and D is clear.

| BASE + | Name | Reads | Does | Statuses |
|---|---|---|---|---|
| `$5800` | `new_game` | | new game, usual position | 0 8 |
| `$5803` | `from_fen` | `in` | new game from [a text](#positions) | 0 1 8 |
| `$5806` | `from_board` | `in` | new game from [70 bytes](#positions) | 0 1 8 |
| `$5809` | `play` | `from`, `to`, `promotion` | plays a move for the side to move, if it is legal | 0 2 4 6 7 8 |
| `$580C` | `back` | `log` | takes back one half-move, or the end of a game with the last move | 0 3 4 8 |
| `$580F` | `go` | [limits](#limits), `flags` | thinks for the side to move, and plays | 0 4 5 6 8 |
| `$5812` | `hint` | limits, `flags` | thinks, and only says the move. Game, log and limits stay as they are | 0 4 5 6 8 |
| `$5815` | `move_now` | | ends the search; its best move so far is played | 0 9 |
| `$5818` | `cancel` | | ends the search; nothing is played | 0 9 |
| `$581B` | `resign` | `side` | the side in `side` gives up | 0 4 6 8 |
| `$581E` | `draw` | | a draw is agreed | 0 4 6 8 |
| `$5821` | `flag` | `side` | the side in `side` has lost on time | 0 4 6 8 |
| `$5824` | `targets` | `from` | where the piece on this square can go: `count` squares, 1 byte each, at `list` | 0 4 6 8 |
| `$5827` | `write_text` | `from`, `to`, `promotion` | writes the move to `text`, as `e2e4` or `e7e8q`: small letters in ASCII | 0 |
| `$582A` | `read_text` | `text` | the other way, small or capital letters. More than a move is none | 0 2 |
| `$582D` | `reset` | | makes the engine ready after [a command that never returned](INTEGRATION.md#if-your-program-is-broken-off) | 0 |
| `$5830` | `ponder` | limits, `flags`, `log` | while the other side is to move: expects a move and [thinks about the answer](INTEGRATION.md#thinking-about-the-answer) | 0 4 5 6 8 10 |
| `$5833` | `reply` | `from`, `to`, `promotion` | tells `ponder` that the other's move has come | 0 9 10 |

- `resign` and `flag` are for the side to move, unless you write the other one to `side`: 0 White, 8 Black.
- `flag` is always a loss, also against a bare king, where the laws of chess give a draw. A host that wants this rule looks at the board and calls `draw`.
- `move_now` and `cancel` change A and flags only. They may come at any moment. If a search gets both, `cancel` wins. `go` and `hint` answer 0 after either, and `why` tells which.
- `ponder` answers 0 if the move that came was the one expected: it is played then, and the engine's answer too. After 10 nothing has been played. It answers 10 if another move came, if the search ended before the move did, and at once if the engine expects none.
- `reply` answers 0 if the move is the one expected: the search goes on, and `jiffies` count from here. 10: it is another one, and the search ends. 9: no `ponder` waits for a move, so keep it for `play`. It changes A and flags only, and does not test whether the move is legal.
- `move_now`, `cancel`, `reply`, `write_text` and `read_text` do not write the field `status`: go by A.
- `targets` answers `count` = 0 for a square without a piece that can move. That is no error.

## The hook

If the high byte of `hook` is not 0, the commands call that address by `JSR` with the number of an event in A. The hook may change A, X, Y and all flags but I. It returns with `RTS`.

| A | Event | Says |
|---|---|---|
| 0 | `TICK` | a search or `back` runs, at least every 50,000 cycles. Return A = 0 to go on, anything else to end the search and play its move. X and Y: the time, low and high byte, if `jiffies` is set. **The zero page is the engine's here**, as in an interrupt |
| 2 | `THINKING` | a search begins |
| 4 | `INFO` | the best move or the depth is another one: `from`, `to`, `promotion`, `score`, `depth_done`, `nodes_done` |
| 6 | `BESTMOVE` | the search of `go` has ended: the same, and `why` |
| 8 | `HINT` | that of `hint` has ended: the same. After `cancel` both say the best found by then |
| 10 | `MOVE` | a move has been played, by whomever: `from`, `to`, `promotion`, `piece`, `taken`, `taken_at`, `rook_from`, `rook_to`, and `text`, the move in the usual notation: `Nbxd2+`, `O-O-O`, `bxc8=Q#` |
| 12 | `UNMOVE` | a move has been taken back: the same without `text` |
| 14 | `POSITION` | another position: draw all 64 squares |
| 16 | `TURN` | `side` is to move, `game_state` is 1 if it is in check, `count` is how many moves it has |
| 18 | `GAMEOVER` | see `result` and `game_state` |
| 20 | `REFUSED` | a command was refused, see `status`. Nothing has changed, but after status 1 there is no position |

A later version may have more events: do nothing for a number that you do not know. All are even.

| Command | Events, in this order |
|---|---|
| `new_game`, `from_fen`, `from_board` | `POSITION`, then `TURN` or `GAMEOVER` |
| `play` | `MOVE`, then `TURN` or `GAMEOVER` |
| `back` | `TICK`s, `UNMOVE`, `TURN` |
| `go` | `THINKING`, `TICK`s and `INFO`s, `BESTMOVE`, `MOVE`, then `TURN` or `GAMEOVER`. Cancelled, it ends with `BESTMOVE` |
| `hint` | `THINKING`, `TICK`s and `INFO`s, `HINT` |
| `ponder` | `TICK`s. If the expected move comes, `INFO`s too, then `MOVE` and `TURN` for that move, `BESTMOVE`, `MOVE`, and `TURN` or `GAMEOVER` for the answer |
| `resign`, `draw`, `flag` | `GAMEOVER` |
| any of these or `targets`, if refused | `REFUSED` alone |

The other six send none, and nor do the answers `BUSY` and `NO_ANSWER`. The answer to a tick of `back` means nothing: taking back always goes to its end, and `move_now` and `cancel` answer 9 then.

**Change `hook` between commands only.** The hook itself may also set it to 0 in the middle of one: then nothing more is heard, and `jiffies` has no clock any more. An interrupt must not: if it comes between the test of `hook` and the jump, the engine jumps to a wrong address.

Without a hook all commands do the same, and nobody hears of it. With one the engine uses `callback` for itself while it thinks, and gives yours back.

## The parameter block

64 bytes at BASE + `$40`, low bytes first.

| Place | Name | Bytes | Written by | |
|---|---|---|---|---|
| 0 | `status` | 1 | engine | [how the call went](#status). It means nothing while a call runs |
| 1 | `flags` | 1 | you | bit 0, `USE_BOOK`: use the opening book, if the image has one; bit 1, `NO_TICK`: [no ticks](#without-ticks) |
| 2 | `in` | 2 | you | address of the text or bytes for a new position |
| 4 | `move` | 2 | you | for `make` |
| 6 | `jiffies` | 2 | you | limit: time |
| 8 | `nodes` | 4 | you | limit: positions searched |
| 12 | `depth` | 1 | you | limit: half-moves looked ahead; 32 is the most |
| 13 | `callback` | 2 | you | address of [your routine](#the-callback); none if the high byte is 0 |
| 15 | `log` | 2 | you | where [the moves of the game](#the-log) go; none if the high byte is 0 |
| 17 | `log_max` | 2 | you | how many moves have room there |
| 19 | `best` | 2 | engine | the move, [in 2 bytes](#squares-and-moves); 0 if there is no legal one |
| 21 | `score` | 2 | engine | [signed](#score), for the side to move |
| 23 | `nodes_done` | 4 | engine | positions searched |
| 27 | `depth_done` | 1 | engine | depth completed; [while a search runs](#what-a-search-reports) 0 means: leave the three before it alone |
| 28 | `game_state` | 1 | engine | [how the game stands](#game_state-and-result) |
| 29 | `count` | 1 | engine | number of legal moves, or of `targets` |
| 30 | `list` | 2 | engine | their address; they are there until the next call |
| 32 | `log_count` | 2 | engine | moves in the log |
| 34 | `stopped` | 1 | engine | not 0: a `stop` waits. You may write 0 when no call runs |
| 35 | `valid` | 1 | engine | 0: there is no position |
| 36 | `trouble` | 1 | engine | not 0: the score is falling, and the search is not done with it |
| 37 | `hook` | 2 | you | address of your routine for events; none if the high byte is 0 |
| 39 | `side` | 1 | both | to move: 0 White, 8 Black. You write who loses, before `resign` and `flag` |
| 40 | `result` | 1 | engine | 0 the game goes on, or who has won |
| 41 | `why` | 1 | engine | [why the search ended](#why) |
| 42 | `piece` | 1 | engine | the piece that moves, [with its colour](#positions) |
| 43 | `taken` | 1 | engine | the piece that it captures, or 0 |
| 44 | `taken_at` | 1 | engine | and its square, which is not `to` in an en passant capture; or `$FF` |
| 45 | `rook_from` | 1 | engine | the way of the rook in castling; or `$FF` |
| 46 | `rook_to` | 1 | engine | the same; or `$FF` |
| 47 | `from` | 1 | both | the move of a command or an event |
| 48 | `to` | 1 | both | |
| 49 | `promotion` | 1 | both | 2 knight, 3 bishop, 4 rook, 5 queen; or 0. Ignored in a move that is no promotion |
| 50 | `number` | 2 | engine | half-moves played since the position was set up; in `UNMOVE` without the one taken back |
| 52 | `check` | 4 | engine | a number for the position: see [two machines](INTEGRATION.md#two-machines) |
| 56 | `text` | 8 | both | a move in ASCII; ends with a 0 |

The first part of the block, up to `trouble`, is that of the bare core. From `hook` on only the commands use it.

### Squares and moves

A **square** is 16 * rank + file, both from 0: a1 is `$00`, h1 `$07`, a8 `$70`. A byte with bit 3 or 7 set is no square.

`from`, `to` and `promotion` are a move in three plain bytes. `move`, `best`, the log and the list of `legal` have a move in **2 bytes**: the square it leaves, then the square it reaches with the piece that a pawn becomes in the two spare bits, 0 queen, `$08` rook, `$80` bishop, `$88` knight. Mask the second byte with `$77` to get the square.

Castling is the move of the king by two files.

### Limits

`jiffies`, `nodes` and `depth`; 0 is none. A search ends at the first that is reached. The engine never changes them.

- **With a hook** a search needs none, unless ticks are off. Without a limit it thinks until `move_now`, or to depth 32.
- **`jiffies`** needs somebody who tells the time: the hook in its tick, or the callback. Without one the answer is `NO_LIMIT`, whatever the other limits are.
- **Without a hook, or with `NO_TICK`**, a search needs `nodes`, `depth` or a callback, or it would never end: `NO_LIMIT`. If something else ends it, `depth` = 32 will do.

### Status

| | Name | |
|---|---|---|
| 0 | `DONE` | done |
| 1 | `BAD_POSITION` | refused, and now there is none until the next new game |
| 2 | `BAD_MOVE` | not legal, or no move; nothing has changed |
| 3 | `NO_TAKE_BACK` | no move to take back, the log has not all of them, or `log` is not set |
| 4 | `NO_POSITION` | set one up first |
| 5 | `NO_LIMIT` | a search that would never end, or `jiffies` without anybody who tells the time |
| 6 | `GAME_IS_OVER` | only a new game or `back` goes on |
| 7 | `WHICH_PIECE` | the move is right, but `promotion` is missing |
| 8 | `BUSY` | another command runs. Only in A, the field stays as it was |
| 9 | `NOT_THINKING` | no search runs that could end, or that waits for a move. Only in A |
| 10 | `NO_ANSWER` | `ponder` has played nothing; from `reply`: the engine expected another move, and then only in A |

### game_state and result

| | Name | |
|---|---|---|
| 0 | `IN_PLAY` | the game goes on |
| 1 | `CHECK` | |
| 2 | `CHECKMATE` | |
| 3 | `STALEMATE` | a draw |
| 4 | `REPEATED` | a draw: the position is there for the third time |
| 5 | `FIFTY_MOVES` | a draw: fifty moves of each side without a capture or a move of a pawn |
| 6 | `INSUFFICIENT` | a draw: nobody can mate |
| 7 | `RESIGNED` | |
| 8 | `AGREED` | a draw |
| 9 | `FLAG_FELL` | lost on time |

If more than one is so, the order is 2, 3, 6, 5, 4, 1. 7 to 9 come from commands only. The commands end the game at once in every draw, without a claim. The bare core plays on after 4, 5 and 6 if you ask it to.

| `result` | Name | |
|---|---|---|
| 1 | `WHITE_WON` | |
| 2 | `BLACK_WON` | |
| 3 | `DRAWN` | |

### why

| | Name | |
|---|---|---|
| 1 | `WHY_DEPTH` | `depth` is reached |
| 2 | `WHY_NODES` | `nodes` is reached |
| 3 | `WHY_TIME` | the time, or your answer to a tick |
| 4 | `WHY_MOVE_NOW` | `move_now` |
| 5 | `WHY_BOOK` | the move is from the opening book |
| 6 | `WHY_CANCEL` | `cancel` |

### Score

About hundredths of a pawn, for the side to move. `MATE` - n, 30000 - n, means that the side to move mates in n half-moves, n - 30000 that it is mated. Above 20000 and below -20000 it is always a mate: no evaluation goes beyond 10000.

## What a search reports

After each iteration, that is each depth completed, `best`, `score`, `nodes_done` and `depth_done` hold what the search would answer if it ended there. An interrupt may read them.

- **While the search runs, if `depth_done` is 0, leave the others alone**: there is none yet, or they are being written. If it is not 0, all four belong together. Read it in the same interrupt as the others.
- **After the search all four are the final answer, whatever `depth_done` is.** It is 0 if the search ended before its first iteration did. The final move may be better than that of the last report, with the same depth.
- A move from the opening book comes with score, nodes and depth 0. That score is no evaluation, so do not show it as one.
- `trouble` is not 0 while at the present depth no move has yet reached the score expected. It is 0 when no search runs.

### Without ticks

With `NO_TICK` in `flags` a search takes as many cycles as without a hook. All events come but `TICK` and `INFO`, for `back` too, and:

- `jiffies` has no clock from the hook. Count the time in your interrupt, and call `move_now`.
- Your interrupt looks for itself at what the search reports. From `THINKING` on that is of this search.
- `callback` is yours alone, and called as the next section says. If its high byte is 0 it costs nothing.

### The callback

A simpler way than the hook, for the bare core and for `NO_TICK`. The engine calls it by `JSR` when a search begins and at least every 50,000 cycles, with nothing in A, and once for each move that `back` or `take_back` plays again. It returns A = 0, or anything else to end the search, and in X and Y the time in jiffies if `jiffies` is set. It may change A, X, Y and all flags but I, and D is clear when it is called. One that returns at once makes a search 5.7% longer. The zero page is the engine's.

## The log

`play`, `go` and `make` write each move to `log`, if it is set and there is room: 2 bytes a half-move. `log_count` says how many are there. The table and the game do not need it; `back` and `take_back` do, and so does [saving](INTEGRATION.md#saving-and-loading).

- Set `log` and `log_max` before the first move. If one move finds no room or no log, taking back gives status 3 until the next new position. It does so too while `log` is not set, and then changes nothing.
- You may move the log between calls, with its moves, but not change them: they are played again without a test.
- It must not lie in the engine's memory, in its zero page or from `$D000` on.

## Positions

`from_fen` and `set_fen` take a FEN in **ASCII** that ends with a 0 byte, 255 characters at most. White's pieces are the codes `$41` to `$5A`, which the C64's keyboard gives without SHIFT. Black's are `$61` to `$7A`; the letters typed with SHIFT are `$C1` to `$DA`, so subtract `$60`. The side to move, `w` or `b`, and the file of an en passant square are small letters too. All six fields must be there, the two numbers at the end as well: `... w KQkq - 0 1`.

`from_board` and `set_board` take 70 bytes: 64 pieces from a8 to h8, then the ranks below, down to h1; the side to move, 0 White; the castling rights, bit 0 White short, 1 White long, 2 and 3 the same for Black; the square an en passant capture goes to, or `$FF`; the half-moves since a capture or pawn move; the number of the move, 2 bytes.

A **piece** is 0 none, 1 pawn, 2 knight, 3 bishop, 4 rook, 5 queen, 6 king, and 8 more for Black.

Both correct castling rights without king and rook at home, an en passant square where no such capture is legal, and a move number of 0. Neither text nor bytes may lie in the engine's zero page.

## The bare core

Nine calls below the commands, for a program that wants to do the rest itself. They send no events and do not know that a game is over. **Do not mix them with the commands in one game**, but for `stop`. A, X and Y hold anything on return, and the flags are as they were: the status is only in `status`.

| BASE + | Name | Reads | Does |
|---|---|---|---|
| `$00` | `init` | | new game, usual position |
| `$03` | `set_fen` | `in` | new game from a text |
| `$06` | `set_board` | `in` | new game from 70 bytes |
| `$09` | `make` | `move`, `log`, `log_max` | plays a move of either side, if it is legal |
| `$0C` | `take_back` | `log`, `callback` | takes back the last move |
| `$0F` | `legal` | | writes the legal moves, `count` of them at `list`, 2 bytes each, and `game_state` |
| `$12` | `state` | | the same |
| `$15` | `search` | limits, `callback`, `flags` | finds a move, and does not play it |
| `$18` | `stop` | | ends the search that runs. Changes C, N and Z only |

A game is: `init`; then for each half-move `make` with the move of the player, or `search` and `make` with `best`; after each `state`, to see whether the game is over. `examples/example.c` is a complete program.

**`stop` is kept if no search runs**, unlike `move_now`: it then ends the next one, even in a new game. So when a search has returned, disarm the timer that calls it, and then write 0 to `stopped`. `make`, `legal` and the others do not look at it.

An interrupt that goes by `depth_done` finds the depth of the search before in the first moments of `search`. Write 0 there before you call it. `go` and `hint` do that for you.

## Longest times

In cycles; a C64 has 985,248 in a second as PAL and 1,022,727 as NTSC. The round numbers are bounds that the tests hold the engine to, the others the most that was measured. None is proven. They are those of the engine with its network; with `EVAL=classic`, `init` and `set_fen` may take 2,000 more, and the longest `take_back` took 1,549,177. Interrupts, your hook and [the screen](INTEGRATION.md#how-long-it-takes) come on top.

| Call | At most | |
|---|---|---|
| `init` | 31,000 | |
| `set_board` | 28,000 | |
| `set_fen` | 91,000 | a text full of leading zeros; a usual one takes a third |
| `legal`, `state` | 57,000 | a position with more moves than games have |
| `make` | 34,000 | |
| `take_back` | 1,502,063 | after 300 half-moves: it plays the game again from its start, so a short game takes less |
| `play` | 122,639 | the most measured; 69,160 in positions from games. It is one `make` and two `state` |
| `new_game`, `from_fen`, `from_board` | | as `init`, `set_fen`, `set_board`, and one `state` |
| `back` | | as `take_back`, and one `state` |
| `targets` | | as one `state` |
| `go` | | the search, and then as `play`: 53,700 more than `search` was measured |
| `ponder` | | 47,178 to the first tick were measured in 200 positions from games. After the right move `MOVE` comes when the search has ended, and then all is as `play` and the end of `go` |
| `move_now`, `cancel`, `reply`, `stop`, `resign`, `draw`, `flag`, `write_text`, `read_text`, `reset` | | nothing that is worth counting |

**How soon a search ends** after `move_now`, `cancel`, `stop` or your answer to a tick: at most 100,000 cycles, a tenth of a second, once it knows a legal move. In the first moments of a search it may know none yet, and there is no bound. The move is always a legal one. The most that was measured from `move_now` to the event `BESTMOVE`, which is no bound either:

| Positions | Cycles | |
|---|---|---|
| from games | 50,261 | 9,600 orders at any moment |
| the same, with the opening book in use | 64,383 | the look into the book comes first |
| rare opening lines, crowded, with the book | 108,178 | 94,049 without the book |
| made so that the first legal move comes late | 340,144 | 0.35 seconds |

[RESULTS.md](RESULTS.md) says how these were found.

`move_now` and `cancel` answer 9 if they come in the first moments of `go` or `hint`: before the event `THINKING`, which is under 300 cycles, they are too early for that search.

## The header

| From BASE | |
|---|---|
| `$20` | `CAISSA` in ASCII; look for it before the first call |
| `$26` | 2, the version of this interface |
| `$27`, `$29` | addresses of working memory and table, 2 bytes each |
| `$2B` | size of the table in KB, times 4 |
| `$2C` | where the zero page begins |
| `$2D` | length of the image, 2 bytes |
| `$3D` | address of the board, 2 bytes: the piece on a square is the byte at board + square. It is right between calls and in every event but the tick |

**The version of the interface** changes only when a program for the old one would no longer work. So compare it, and refuse an engine with another one. **The version of the engine** is in three bytes at `caissa_version`, BASE + `$5FFD`: major, minor and patch. It changes with every release. `CAISSA_VERSION_MAJOR`, `_MINOR` and `_PATCH` are those that the include file came with.
