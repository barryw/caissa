# When it does not work

Look for what you see. The details are behind the links.

## Nothing comes back

| You see | Cause | Do |
|---|---|---|
| a crash or a hang at the first call | The engine is not there: the file is missing, cut short or two bytes off. `core.bin` has no load address, `core.prg` has one | [Look for its name](INTEGRATION.md#setting-up) before the first call |
| the same, and the name is there | Not all of its memory is RAM: image, working memory or table lie under a ROM that is switched in, or in I/O | [Where it may lie](INTEGRATION.md#where-it-may-lie) |
| the same, on a computer or accelerator with another processor | It is no NMOS 6502, and the engine uses undocumented opcodes | It cannot run there |
| the same, after your program has grown | Your program, its variables or its stack reach the engine | End below `CAISSA_BASE`, or place the engine [elsewhere](INTEGRATION.md#at-other-addresses) |
| `go` does not return | No limit, and nobody ends the search. That is right with a hook: it thinks until `move_now`, or to depth 32 | Write [limits](API.md#limits), or end it from [the tick or an interrupt](INTEGRATION.md#ending-a-search) |
| `go` does not return, although the interrupt has called `move_now` | It came in the first moments of the search, and the answer was 9 | [Repeat it](INTEGRATION.md#by-time) until it answers 0 |
| every command answers 8 | One of them has not returned: you call from the hook, or your program was broken off | Give commands [in one place](INTEGRATION.md#the-loop-one-command-after-the-other). After a break [`reset`](INTEGRATION.md#if-your-program-is-broken-off) |
| the program is gone to BASIC in the middle of a search | RUN/STOP with RESTORE | [Turn RESTORE off](INTEGRATION.md#runstop-with-restore) |

## It plays, but strangely

| You see | Cause | Do |
|---|---|---|
| nonsense moves, wrong pieces or a crash, not each time | An interrupt, the tick or the callback uses the engine's zero page, `$02` to `$5A`. So does one that is written in C | [The zero page](INTEGRATION.md#the-zero-page) |
| wrong scores or a hang, only with interrupts | A handler or the hook changes I, for example with `CLI`, or does not give back A, X, Y or the D flag of what it broke into | Leave I alone in the hook. End a handler with `RTI`, or by the KERNAL's |
| the engine moves at once, always | An old order: `now` of your own, or a `stop` of the bare core that came when no search ran. The next search gets it | Clear yours [before each `go`](INTEGRATION.md#by-time). With the bare core write 0 to [`stopped`](API.md#the-bare-core) |
| the engine moves at once, sometimes, in the first moves | The opening book: `why` is 5 | Bit 0 of `flags` |
| the engine always answers a game in the same way | At a level by depth or nodes it does | Limit it by time, or change the limits a little |
| a shown score of 0 at depth 0 | A move from the book, or a search that ended before its first iteration | Do not show it |
| garbage in the thinking that your interrupt shows | `depth_done` was 0: the values are being written | [What a search reports](API.md#what-a-search-reports) |
| the wrong side has lost on time | The clock fell when the move was just played, and `flag` took the side to move | [Note who it was](INTEGRATION.md#by-a-tournament-clock) in the interrupt, and write `side` |
| the clock falls although the engine should have moved | `move_now` is obeyed within a tenth of a second, sometimes later, and then the move is played | [Keep a reserve](INTEGRATION.md#by-a-tournament-clock) |
| moves take longer than in the tables | The screen, the KERNAL's interrupt and the ticks take their part | Blank the screen, or [turn the ticks off](API.md#without-ticks) |
| a typed move is obeyed as a command, or answered too early | Keys that wait from the time when the engine thought | [Drop them in the tick](INTEGRATION.md#from-a-key) |

## A command is refused

| Status | Common cause |
|---|---|
| 1 at `from_fen` | The FEN is in the codes of the C64, not ASCII; the two numbers at its end are missing; or it has no 0 behind it. [Positions](API.md#positions) |
| 2 at `play` | The square is 8 * rank + file, not [16](API.md#squares-and-moves). Or it is the second byte of `best`, with a promotion in it: mask it with `$77` |
| 3 at `back` | `log` was not set before the first move, or `log_max` is too small. [The log](API.md#the-log) |
| 4 | No `new_game` yet, or the last position was refused |
| 5 | `jiffies` without a hook that has ticks, or no limit at all. [Limits](API.md#limits) |
| 6 | The game is over, by a draw too: the third repetition and fifty moves need no claim |
| 7 | A pawn on the last rank, and `promotion` is 0. [The player's move](INTEGRATION.md#the-players-move) |

## The hook

| You see | Cause | Do |
|---|---|---|
| the search ends at once, `why` is 3 | The tick returns with something in A | `lda #0` before its `RTS` |
| `jiffies` ends the search at a wrong time | The tick does not return the time in X, low, and Y, high; or the clock went on between the two reads | Read it as [the tick of `chess.c`](INTEGRATION.md#from-a-key) does |
| a crash, very seldom, after an interrupt has cleared `hook` | It came between the engine's test and its jump | Change `hook` [between commands](API.md#the-hook) |
| wrong letters in `text` on the screen | It is ASCII with small letters | [The move as text](INTEGRATION.md#the-move-as-text) |
| two events follow each other, and the second has another move | `read_text` in the hook writes `from` and `to` | Read what you need before you call it |

## Assembling

| You see | Cause | Do |
|---|---|---|
| `CAISSA_BASE` is not defined | The include needs it | Define it before the include |
| ACME: "Number out of range" for the difference of two `caissa_` names | ACME takes a number with four digits for one of 16 bits | `#<(caissa_to - caissa_from)` |
| ld65: segment `CODE` overflows | `none.cfg` has less room than the engine needs | The option in [GETTING-STARTED.md](GETTING-STARTED.md#3-assemble-and-run) |
| a program in C hangs when it ends | That is how C64 programs of llvm-mos end | `-l:save-basic.o -lexit-custom` |
