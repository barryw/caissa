# The chess core in your own C64 program

The core is a block of 6502 code and data that plays chess. Your program, the host, loads it, writes what it wants into a block of parameters, calls an entry of a jump table and reads the answer.

**The core is only about chess**: position, rules, moves, search, result. It draws nothing, reads no keys and no clock, knows no disk and no network, calls neither KERNAL nor BASIC, and does not ask who plays a side. All of that is the host's.

- [A game with a user interface](#a-game-with-a-user-interface) is all that most programs need. The nine calls of [the bare core](#the-bare-core) are for a host that wants to do the rest itself.
- `examples/chess/chess.c` is a plain game with everything of that section: hook, commands, levels, hints, taking back. `make run` starts it in VICE.
- `examples/example.c` and `examples/example.bas` are complete hosts for the bare core. `make hosts` builds both and puts them on a disk with the core, `build/6502/hosts.d64`.
- `src/include/caissa_core.h` is the interface for C. `make headers` makes the same for assemblers out of it: `build/6502/caissa.a` for ACME, `caissa.asm` for KickAssembler, `caissa.inc` for ca65. Define `CAISSA_BASE` before you include one; then `jsr caissa_go` and `lda caissa_from` work.
- `src/game.s` and `src/api.s` are the exact contract; this text explains it.

Every number here was measured, in a simulator that counts cycles, or in VICE where that is said. **Nothing here has been tried on a real C64.** Where it says "at most", that is the most measured, not a proven bound, unless it is called a limit.

## What it needs

An NMOS 6502, 6510 or 8500, for the core uses undocumented opcodes, and this memory. The addresses are those of the default build; you can choose others, [when you load the engine](#placing-the-engine-when-it-is-loaded) or [when you build it](#building-an-image-for-other-addresses):

| Address | Bytes | |
|---|---|---|
| `$0002`-`$005A` | 89 | zero page, only while a call runs; your bytes are back when it returns |
| stack | 48 | limit, with the return address of your `JSR`; what your callback and interrupts use comes on top |
| `$2000`-`$7FFF` | 24,576 | the image: code and tables; it ends at `$87FE`, 26,623 bytes, with the opening book, and then working memory and table have to lie elsewhere |
| `$8000`-`$8FFF` | 4,096 | working memory; it holds the game between calls |
| `$9000`-`$9FFF` | 4,096 | table of positions already searched; 2 KB or none is possible |

All of it must be RAM that the processor sees during a call: not under BASIC, KERNAL or I/O while these are switched in. The core does not need them and never switches them. Outside its own memory and what you point it to it reads nothing from `$A000` on, except the byte at `$B7A0`, and one more below `$C000` if the zero page begins at `$79` to `$98`. It ignores both, so whatever is there does no harm.

**The image must lie in RAM, because the core writes in it:** the parameter block, operands of its own instructions, and 128 bytes at BASE + `$3800`. Nothing of that but the parameter block has to be kept between calls.

`core.bin` has no load address. `core.prg`, which `make hosts` makes, has one, so that `LOAD"CORE",8,1` puts it in its place.

## The header

| From BASE | |
|---|---|
| `$20` | `CAISSA` in ASCII; look for it before the first call |
| `$26` | 2, the version of this interface |
| `$27`, `$29` | addresses of working memory and table, 2 bytes each |
| `$2B` | size of the table in KB, times 4 |
| `$2C` | where the zero page begins |
| `$2D` | length of the image, 2 bytes |
| `$3D` | address of the board, 2 bytes: the piece on a square is the byte at board + square, numbered as in `set_board`. It is right between calls and in every event but the tick |

The version of the engine is not in the header, which has no room for it, but in the last three bytes of the image without its book, at `$5FFD`: major, minor and patch, 1, 0 and 0 for 1.0.0. It changes with every release, the version of the interface only when a program for the old one would no longer work. The include files have the place as `CAISSA_VERSION`, or `caissa_version`, and what they came with as `CAISSA_VERSION_MAJOR`, `_MINOR` and `_PATCH`.

## A release

`make release` makes `build/release/caissa-VERSION.tar.gz` and `.zip`, with all that a program needs, so that nobody has to build the engine:

| | |
|---|---|
| `engine/` | `core.bin` for the default addresses, its symbols, and `caissa.rel` |
| `engine-with-book/` | the same with the opening book; the table of this `core.bin` is at `$C000` |
| `place.py`, `place.bin` | [put `caissa.rel` where you want it](#placing-the-engine-when-it-is-loaded) |
| `include/` | the interface for C, ACME, KickAssembler and ca65 |
| `chess.prg` | the game of chess |
| `caissa.d64` | a disk with the game, both engines, both `caissa.rel` and `place.bin`, each with a load address: `$2000`, and `$C000` for `place`. Only if `c1541` was there |

## A game with a user interface

Your program calls **commands**, and the core calls one routine of yours, the **hook**, whenever something has happened. Three rules:

1. A command is a `JSR` to BASE plus its entry. What it reads and answers is in [the parameter block](#the-parameter-block). It returns its status in A, 0 = done, with the Z flag set accordingly.
2. The hook gets the number of an event in A. It may do what it likes, for the zero page is yours, but give no command: the next one comes when the last has returned. Only `move_now`, `cancel`, `write_text` and `read_text` are taken from the hook; the others answer 8, busy, and do nothing. Change `hook` between commands; if it becomes 0 in the middle of one, nothing more is heard, and `jiffies` has no clock.
3. The **tick** alone is like an interrupt: it has to be quick, and leaves the core's zero page alone.

| Entry | Command | Reads | Does |
|---|---|---|---|
| `$5800` | `new_game` | | new game, usual position |
| `$5803` | `from_fen` | `in` | new game from a text, see [Positions](#positions) |
| `$5806` | `from_board` | `in` | new game from 70 bytes |
| `$5809` | `play` | `from`, `to`, `promotion` | plays a move for the side to move, if it is legal |
| `$580C` | `back` | | takes back one half-move; call it twice to give the player another try |
| `$580F` | `go` | limits, `flags` | the core thinks for the side to move, and plays |
| `$5812` | `hint` | limits, `flags` | the core thinks, and only says the move |
| `$5815` | `move_now` | | ends the search; its best move so far is played |
| `$5818` | `cancel` | | ends the search; nothing is played |
| `$581B` | `resign` | `side` | the side in `side` gives up |
| `$581E` | `draw` | | a draw is agreed |
| `$5821` | `flag` | `side` | the side in `side` has lost on time |
| `$5824` | `targets` | `from` | where the piece on this square can go: `count` squares, one byte each, at `list` |
| `$5827` | `write_text` | `from`, `to`, `promotion` | writes the move to `text`, as `e7e8q` |
| `$582A` | `read_text` | `text` | the other way, small or capital letters; status 2 if it is no move |
| `$582D` | `reset` | | makes the core ready again after [a command that never returned](#if-your-program-is-broken-off) |

`resign` and `flag` are for the side to move unless you write the other one to `side`: 0 White, 8 Black.

| A | Event | Says |
|---|---|---|
| 0 | tick | a search or `back` runs. Return A = 0 to go on; anything else ends the search, and its move is played. X and Y: the time, if `jiffies` is set. It comes at least every 50,000 cycles |
| 2 | thinking | a search begins |
| 4 | info | the best move or the depth is another one: `from`, `to`, `promotion`, `score`, `depth_done`, `nodes_done` |
| 6 | bestmove | the search of `go` has ended: the same, and `why` |
| 8 | hint | that of `hint` has ended: the same. After `cancel` both say the best found by then |
| 10 | move | a move has been played, by whomever: `from`, `to`, `promotion`, `piece`, `taken`, `taken_at`, `rook_from`, `rook_to`, and `text`, the move as in `Nbxd2+` or `O-O` |
| 12 | unmove | a move has been taken back: the same without `text` |
| 14 | position | another position: draw all 64 squares |
| 16 | turn | `side` is to move, `game_state` is 1 if it is in check, `count` is how many moves it has |
| 18 | gameover | see `result` and `game_state` |
| 20 | refused | a command was refused, see `status`; nothing has changed |

A later version may have more events: do nothing for a number that you do not know. All are even, so a table of addresses does for them:

```
hook:   cmp #21                 ; A is 0 for the tick, and has to be 0 again
        bcs 1f
        tax
        lda events+1,x
        pha
        lda events,x
        pha
        txa
1:      rts
events: .word tick-1, thinking-1, info-1, bestmove-1, hinted-1
        .word moved-1, unmoved-1, position-1, turn-1, over-1, refused-1
```

| Command | Events, in this order |
|---|---|
| `new_game`, `from_fen`, `from_board` | position, then turn or gameover |
| `play` | move, then turn or gameover |
| `back` | ticks, unmove, turn |
| `go` | thinking, ticks and infos, bestmove, move, then turn or gameover; cancelled, it ends with bestmove |
| `hint` | thinking, ticks and infos, hint |
| `resign`, `draw`, `flag` | gameover |
| any of these or `targets`, if refused | refused |

`move_now`, `cancel`, `reset` and the two for texts send none, and nor does the answer busy.

**To set it up**, write `hook`, and `log` and `log_max` if moves are to be taken back; then call `new_game`. Without a hook, its high byte 0, all commands work the same, and nobody hears of it. With one the core uses `callback` for itself while it thinks, and gives yours back.

**A whole game**, with keys and a clock in an interrupt. `core` is the parameter block, `ui` your own variables, and the tests run this as it stands:

```
def interrupt():
    if ui.running != NONE and ui.clock[ui.running] == 0 and not ui.wish:
        ui.loser = ui.running                   # now, for by the time of `flag` the other side may be to move
        ui.wish = FLAG
    pressed = key()
    if pressed == "new game":  ui.wish = NEW
    if pressed == "move now":  ui.now = 1
    if ui.now and move_now() == 0:  ui.now = 0  # 9 is too early: again in the next interrupt
    if ui.wish:  cancel()

def hook(event):
    if event == TURN:                    ui.running = core.side
    if event in (POSITION, GAMEOVER):    ui.running = NONE
    show(event)

def main():
    core.hook, core.log, core.log_max = hook, LOG, 300
    ui.running = NONE;  ui.clock = START;  ui.wish = 0
    new_game()
    while True:
        if ui.wish == NEW:
            ui.running = NONE;  ui.clock = START;  ui.wish = 0
            new_game()
        elif ui.wish == FLAG:
            ui.running = NONE;  ui.wish = 0
            if not core.result:  core.side = ui.loser;  flag()
        elif not core.result and ui.player[core.side] == COMPUTER:
            core.nodes, core.depth, core.jiffies = ui.level[core.side]
            ui.now = 0                          # a key from before is not for this move
            go()
        else:
            what = wait()                       # for a wish, a key, or a move of the player or from the network
            if what == "move" and not core.result:
                core.from, core.to = ui.move;  core.promotion = 0
                if play() == WHICH_PIECE:  core.promotion = ask_which();  play()
            if what == "hint" and not core.result:
                core.nodes, core.depth, core.jiffies = ui.level[HINT]
                ui.now = 0
                hint()
            if what == "back":  back();  back()
```

- **The limits** are those of [a search](#levels): the core never changes them, so what you write before `go` or `hint` is the level of that one. With a hook a search needs none, unless you [switch the ticks off](#without-ticks): it then thinks until `move_now`, or depth 32.
- **`move_now` and `cancel`** may come from an interrupt at any moment, and change A and flags only. When no search runs they answer 9 and nothing is kept, so nobody has to clean up. In the first 150 cycles of `go` they are too early for that search and answer 9, too. So keep the wish yourself and repeat the call in each interrupt, as `now` and `wish` above, until it answers 0; and drop an old `now` before the next `go`.
- **How soon `move_now` is obeyed**: from the order to bestmove at most 50,261 cycles in 9,600 tries at any moment in positions from games, 64,383 with the opening book in use. Before a first legal move is known it depends on the position: 340,144 cycles is the most found, a third of a second, in positions made to be slow. The move is always a legal one.
- **`hint`** leaves the game, its log, the repetition and the limits as they were. What it has thought stays in the table and helps the next search.
- **During `back`** the answer of a tick means nothing: taking back always goes to its end. `move_now` and `cancel` answer 9 then.
- **To undo a resignation**, and also `draw` or `flag`: `back` takes the last move back as well, and leaves it in `from`, `to` and `promotion`, so call `play` with them as they are. If no move has been played, `back` answers 3, and only a new game goes on.
- **`text`** needs small letters on the screen: `bxc3` is a move of a pawn, `Bxc3` one of a bishop. With capitals only, as the C64 begins, show what `write_text` makes, `E2E4`; it is right in capitals too.
- **`promotion`** is 2 knight, 3 bishop, 4 rook, 5 queen. With 0 `play` answers 7 if the move needs one. It is ignored in a move that is no promotion.
- **After gameover** only a new game or `back` goes on; the rest answers 6. The draws by repetition, by fifty moves and for want of material end the game here at once, without a claim.
- An illegal move answers 2. After a bad position, 1, there is none until the next new game.

**Who plays which side** is not the core's business: `play` and `go` are for whichever side is to move, at any time. So these need nothing more, and the players may change in the middle of a game:

- **Two people**: only `play`. The core is the referee: it knows legal moves, check and every end of a game. No search runs, and an image with `TT_KB=0` does as well.
- **The computer against a person**, of either colour.
- **The computer against itself**, with the limits of its side before each `go`. Both sides share one table, so what one has thought helps the other: after a search to depth 5 the reply to depth 4 took 5,116 nodes in 30 positions, and 62,624 with an empty table.

**Two machines**: `from`, `to`, `promotion`, `number` and `check`, 9 bytes in one piece from place 47 on, tell another machine of a move; send them in the event move. Put the first three into the other core's block and call `play`: it judges them like any move, and nothing changes if it refuses. Then `number`, the half-moves played, and `check` have to be the same on both sides. `check` depends on the position alone, that is pieces, side to move, castling and a possible en passant capture, and is the same at every address and in every build of this version. It is no protection against somebody who wants to cheat. If the line was lost, `log` has the whole game: `new_game`, and then `play` each of its [moves](#the-parameter-block); `promotion` = 5 does no harm where it is none.

**In C** all events but the tick can go to a function, for the zero page is yours in them. The tick is in assembly. This one, of `examples/chess/chess.c`, looks at the keys and at the clock of the KERNAL, 60 a second:

```c
__attribute__((used)) volatile uint8_t wish;            /* the key that ended the search */
__attribute__((used)) volatile uint16_t began, limit;   /* of this search */
__attribute__((used)) volatile uint8_t sure;            /* a new game has been asked for once */

__attribute__((used)) void heard(uint8_t event)
{
    if (event == CAISSA_EVENT_MOVE) show_move(CAISSA->from, CAISSA->to);
}
void hook(void);
__asm__(
    "        .text\n"
    "hook:   tax\n"
    "        beq tick\n"
    "        jmp heard\n"
    "tick:   lda 0xC6\n"                       /* how many keys wait */
    "        beq 1f\n"
    "        jsr 0xFFE4\n"                     /* GETIN: the first of them. For it the KERNAL needs nothing from $02 to $8F */
    "        cmp #0x86\n"
    "        bcc 3f\n"
    "        cmp #0x8C\n"
    "        bcs 3f\n"
    "        sta wish\n"
    "        jmp " CAISSA_ASM(CAISSA_CANCEL) "\n"      /* answers 0 */
    "3:      ldx #0\n"                         /* any other key is a no, if a new game has been asked for */
    "        stx sure\n"
    "        cmp #0x20\n"
    "        beq 2f\n"
    "1:      ldy 0xA1\n"                       /* the KERNAL's clock, which may go on between two reads */
    "        lda 0xA2\n"
    "        cpy 0xA1\n"
    "        bne 1b\n"
    "        sec\n"
    "        sbc began\n"
    "        tax\n"
    "        tya\n"
    "        sbc began+1\n"
    "        cpx limit\n"
    "        sbc limit+1\n"
    "        lda #0\n"
    "        rol\n"                            /* 1 if the limit is reached */
    "2:      rts\n");
```

SPACE and the end of the time answer something else than 0, so the move is played. One of the function keys F2 to F7, for the KERNAL `$86` to `$8B`, is noted and `cancel` called, whose answer, 0, is also that of the tick; the loop of the program obeys the key when `go` has returned. All other keys are dropped: a person types the next move too early, and its letters and digits must not be commands. `CAISSA->hook = hook` and `caissa_new_game()` begin; before each `go` the program sets `began` and `limit`. Build it so that the variables stay out of the zero page, with llvm-mos `-mlto-zp=0`.

What it costs: `play` at most 122,639 cycles, 69,160 in positions from games. `go` takes 53,700 more than the bare `search`, for the move and the state after it. The ticks make a search 8.5% slower.

### Without ticks

With bit 1 of `flags` set, `CAISSA_NO_TICK`, a search takes as many cycles as without a hook. All events come but tick and info, for `back` too, and three things are different:

- **The search needs `nodes` or `depth`**; 32 will do if `move_now` ends it. `jiffies` has no clock: with it the answer is 5. Count the time in your interrupt, and call `move_now`, which works as ever.
- **Your interrupt looks for itself** at `best`, `score`, `nodes_done` and `depth_done`, which the core writes at the end of each iteration. From the event thinking to bestmove or hint they are of this search. Read `depth_done` in the same interrupt as the others, and if it is 0 leave them alone: there is none yet, or it is being written. If it is not 0, all of them are of one iteration. `best` is a move [as in the log](#the-parameter-block), and the interrupt must not use the core's zero page to show it. A better move within an iteration is not seen.
- **`callback` is yours alone.** 0 in its high byte costs nothing. If you have one, `go`, `hint` and `back` call it as [the bare core](#ending-a-search-of-the-bare-core) does: at least every 50,000 cycles, with nothing in A; not 0 in A ends the search, X and Y are the time if `jiffies` is set, and the search is about 7% slower.

### If your program is broken off

A command that never returns, because of RUN/STOP with RESTORE or because the hook or an interrupt has set the stack back, leaves the core busy: every further command answers 8. **Call `reset`** then. Call it at the start of your program, too, if the core may be in memory from the last run; when nothing was broken off it changes nothing.

- Call it only when no call of the core runs any more, so never from the hook or an interrupt that goes back to one.
- After it `callback` is yours again, no order waits, and `new_game`, `from_fen` and `from_board` work.
- **The game goes on** if the hook broke off in any event but tick, thinking and info. A command that had said move or unmove has played it or taken it back; in bestmove the move is not played yet. Everywhere else the position is lost, `valid` is 0, and the other commands answer 4. The moves are still in `log`, and `number` says how many: note it, set up the position that the game began with, and `play` them again.
- Your own bytes in the core's zero page are lost, unless it was in an event.
- It also repairs the core after a call of the bare core that was broken off, but does not know of it: set up a position then.

## The bare core

`JSR` to BASE plus the entry. These calls send no events, and do not know that a game is over. Do not mix them with the commands in one game, but for `stop`. Registers are not used: A, X and Y hold anything on return, and the flags are as they were.

| Entry | Call | Reads | Does |
|---|---|---|---|
| `$00` | `init` | | new game, usual position |
| `$03` | `set_fen` | `in` | new game from a text |
| `$06` | `set_board` | `in` | new game from 70 bytes |
| `$09` | `make` | `move`, `log`, `log_max` | plays a move of either side, if it is legal |
| `$0C` | `take_back` | `log`, `callback` | takes back the last move |
| `$0F` | `legal` | | writes the legal moves and the state of the game |
| `$12` | `state` | | the same |
| `$15` | `search` | limits, `callback`, `flags` | finds a move, and does not play it |
| `$18` | `stop` | | ends the search that runs |

A game is: `init`; then for each half-move `make` with the move of the player, or `search` and `make` with `best`; after each `state`, to see whether the game is over.

**Only `stop` may be called while another call runs**, from an interrupt or the callback. Leave the parameter block alone until the call returns, but for reading what a search reports.

## The parameter block

64 bytes at BASE + `$40`, low bytes first. The names are those of `caissa_core.h`.

| Place | Name | Bytes | Written by | |
|---|---|---|---|---|
| 0 | `status` | 1 | core | how the call went; means nothing while it runs |
| 1 | `flags` | 1 | host | bit 0: use the opening book, if the image has one; bit 1: [no ticks](#without-ticks) |
| 2 | `in` | 2 | host | address of the text or bytes for a new position |
| 4 | `move` | 2 | host | for `make` |
| 6 | `jiffies` | 2 | host | limit of a search: time; needs a callback |
| 8 | `nodes` | 4 | host | limit: positions searched |
| 12 | `depth` | 1 | host | limit: half-moves looked ahead; 32 is the most |
| 13 | `callback` | 2 | host | address of your routine; none if the high byte is 0 |
| 15 | `log` | 2 | host | where `make` writes the moves of the game; none if the high byte is 0 |
| 17 | `log_max` | 2 | host | how many moves, of 2 bytes each, have room there |
| 19 | `best` | 2 | core | the move; 0 if there is no legal one |
| 21 | `score` | 2 | core | signed, about hundredths of a pawn, for the side to move |
| 23 | `nodes_done` | 4 | core | positions searched |
| 27 | `depth_done` | 1 | core | depth completed. While a search runs, 0 means: leave the three before it alone |
| 28 | `game_state` | 1 | core | by `legal` and `state` |
| 29 | `count` | 1 | core | number of legal moves |
| 30 | `list` | 2 | core | their address; there until the next call |
| 32 | `log_count` | 2 | core | moves in the log |
| 34 | `stopped` | 1 | core | not 0: a `stop` waits; you may write 0 when no call runs |
| 35 | `valid` | 1 | core | 0: there is no position |
| 36 | `trouble` | 1 | core | not 0: the score is falling, and the search is not done with it |
| 37 | `hook` | 2 | host | address of your routine for events; none if the high byte is 0 |
| 39 | `side` | 1 | both | to move: 0 White, 8 Black; you write who loses, before `resign` and `flag` |
| 40 | `result` | 1 | core | 0 the game goes on, 1 White has won, 2 Black, 3 a draw |
| 41 | `why` | 1 | core | the search ended: 1 `depth`, 2 `nodes`, 3 time or the answer to a tick, 4 `move_now`, 5 the move is from the opening book, 6 `cancel` |
| 42 | `piece` | 1 | core | the piece that moves, numbered as in `set_board` |
| 43 | `taken` | 1 | core | the piece that it captures, or 0 |
| 44 | `taken_at` | 1 | core | and its square, which is not `to` in an en passant capture; or `$FF` |
| 45 | `rook_from` | 1 | core | the way of the rook in castling; or `$FF` |
| 46 | `rook_to` | 1 | core | the same; or `$FF` |
| 47 | `from` | 1 | both | the move of a command or an event |
| 48 | `to` | 1 | both | |
| 49 | `promotion` | 1 | both | 2 to 5, a piece without its colour; or 0 |
| 50 | `number` | 2 | core | half-moves played since the position was set up; in the event unmove without the one taken back |
| 52 | `check` | 4 | core | a number for the position |
| 56 | `text` | 8 | both | a move in ASCII; ends with a 0 |

From 37 on the commands use the block, not the calls of the bare core. `from`, `to` and `promotion` are a move in three bytes, of plain squares and a piece; `move`, `best`, the list and the log have it in two:

A limit of 0 is none. A search with several ends at the first that is reached. `jiffies` without a callback is refused, whatever the other limits are.

A **square** is 16 * rank + file, both from 0: a1 is `$00`, h1 `$07`, a8 `$70`. A **move** is the square it leaves, then the square it reaches, with the piece that a pawn becomes in the two spare bits: 0 queen, `$08` rook, `$80` bishop, `$88` knight. Mask the second byte with `$77` to get the square. Castling is the move of the king by two files.

A **score** of 30000 - n means that the side to move mates in n half-moves, n - 30000 that it is mated. From 20000 on, and below -20000, it is always a mate: no evaluation goes beyond 10000.

| `status` | |
|---|---|
| 0 | done |
| 1 | bad position: refused, and now there is none |
| 2 | bad move: not legal, nothing changed |
| 3 | no move to take back, the log has not all of them, or `log` is not set |
| 4 | no position: call `init`, `set_fen` or `set_board` first |
| 5 | search refused: neither nodes nor depth nor a callback, so it would never end; or `jiffies` without a callback |
| 6 | the game is over |
| 7 | the move is right, but `promotion` is missing |
| 8 | busy: another command runs. Only in A |
| 9 | no search runs that could end. Only in A |

| `game_state` | |
|---|---|
| 0 | the game goes on |
| 1 | check |
| 2 | checkmate |
| 3 | stalemate |
| 4 | draw: the position is there for the third time |
| 5 | draw: fifty moves without a capture or a move of a pawn |
| 6 | draw: nobody can mate |
| 7 | resigned |
| 8 | draw: agreed |
| 9 | lost on time |

7 to 9 are only for commands. In a draw from 4 on the bare core plays on if you ask it to.

## Positions

`set_fen` takes a FEN in **ASCII** that ends with a 0 byte, 255 characters at most. White's pieces are the codes `$41` to `$5A`, which the C64's keyboard gives without SHIFT. Black's are `$61` to `$7A`; the letters typed with SHIFT are `$C1` to `$DA`, so subtract `$60`. The side to move, `w` or `b`, and the file of an en passant square are small letters too. All six fields must be there, the two numbers at the end as well: `... w KQkq - 0 1`.

`set_board` takes 70 bytes: 64 pieces from a8 to h8, then the ranks below, down to h1. Each is 0 or 1 pawn, 2 knight, 3 bishop, 4 rook, 5 queen, 6 king, and 8 more for Black. Then come the side to move (0 White); the castling rights (bit 0 White short, 1 White long, 2 and 3 the same for Black); the square an en passant capture goes to, or `$FF`; the half-moves since a capture or pawn move; the number of the move, 2 bytes.

Neither may lie in the core's zero page, and nor may the log.

## Ending a search of the bare core

**Use an interrupt that calls `stop`.** It costs the search nothing. The core never blocks interrupts and never changes the I flag. `stop` only sets a flag and may come at any moment:

```
        lda time_is_up          ; yours, outside the core's zero page
        beq 1f
        lda #0                  ; once is enough
        sta time_is_up
        jsr $2018               ; stop; changes C, N and Z
1:
```

The search needs a limit all the same, or it is refused: `depth` = 32 is as good as none. After it returns, disarm your timer and **then write 0 to `stopped`**. A `stop` that comes too late would otherwise end the next search as soon as that knows a legal move, even in a new game.

**The callback** is the other way. The core calls it with `JSR` when a search begins, and at least every 50,000 cycles (a limit; 36,072 measured), usually several times for each position searched. It returns A = 0, or anything else to end the search, and in X and Y the time in jiffies, low and high byte, if `jiffies` is set. It may change A, X, Y and all flags but I. It makes the search about 7% slower (3,680 cycles for a position instead of 3,437).

**How soon it ends**: once the search knows a legal move, at most 100,000 cycles after the order (a limit), a tenth of a second. Set your timer that much early. In the first moments of a search it may know none yet, and there is no bound: 88,910 cycles from the first instruction in the positions tested first, but 275,000 in a valid position made to be slow. With the book in use the look into it comes first and adds up to 20,000 cycles: in one set of positions the most went from 91,735 to 105,767.

What your interrupts, the callback and the screen take comes on top of all these.

## Interrupts, the callback and the zero page

While a call runs, `$02` to `$5A` belong to the core. **An interrupt and the callback must use nothing there.** Everything else in the zero page stays yours.

- **RUN/STOP with RESTORE** makes the KERNAL go to BASIC at once, also in the middle of a call. The core's bytes are then in `$02` to `$5A`, and those of BASIC or of your program are lost. RESTORE comes by the vector at `$0318`, and `SEI` does not hold it off. Point that to an `RTI` while calls run, and put the old address back at the end. Change only one of its two bytes, for RESTORE may come between two writes and would jump to a mixed address. The KERNAL's own address is `$FE47`, and there is an `RTI` at `$FEC1` (KERNAL 901227-03): so `example.c` writes only the low byte, and in BASIC `POKE 792,193` does it and `POKE 792,71` undoes it. **That is right only while the vector holds the KERNAL's own address.** If a cartridge, a fastloader or a monitor has moved it, set both bytes to an `RTI` of your own and put both back, best while nothing can cause an NMI. If RUN/STOP is down when the call returns, BASIC breaks off before that second POKE, and RESTORE stays off until you type it. During a call RESTORE alone and RUN/STOP alone do no harm. If it has happened, [`reset`](#if-your-program-is-broken-off) makes the core ready again.
- **The KERNAL's interrupt** may go on: its variables begin at `$90`. If you move the zero page, keep it below that: ZP from `$02` to `$37`.
- **A C compiler works in the zero page too.** Compiled code is fine before and after a call, but not during one. So write the callback and interrupts in assembly, as `example.c` does, or build an image with a ZP that your compiler leaves alone. The second was not tried here.
- **Compilers may put variables there.** llvm-mos does, unless you give it `-mlto-zp=0`. A log, a FEN or a counter of your interrupt that lands in the core's bytes is lost.

## Time

| | Cycles at most | |
|---|---|---|
| `legal`, `state` | 56,662 | 166 legal moves; 23,321 in crowded positions made by chance |
| `make` | 33,626 | |
| `init` | 30,235 | |
| `set_board` | 27,212 | |
| `set_fen` | 31,006 | 90,212 for a text full of leading zeros |
| `take_back` | 1,502,063 | after 300 half-moves, about 1.5 seconds; it plays the game again from its start, so a short game takes less. It calls the callback once for each move, but cannot be ended |

These calls do not look at `stop`, and only `take_back` uses the callback.

**The screen takes time.** The numbers above are without it. For 100 nodes from the usual position the simulator needs 323,918 cycles, and VICE exactly as many with screen and interrupts off. With the screen on and the KERNAL's interrupt running VICE needs about 347,400 on PAL and 350,500 on NTSC, 7 to 8% more. The time also depends on what is left in the table from a game before: 340,182 cycles after the same search in the same place.

## Levels

**By time**, for a player who wants a strong opponent. In 200 positions from games, a cycle of the C64 being 1/985,248 second, without screen and interrupts:

| Time | Jiffies | Nodes | Depth | Depth in 90% of the positions |
|---|---|---|---|---|
| 5 s | 300 | 1,453 | 4 | 2 to 6 |
| 30 s | 1,800 | 8,338 | 5 | 4 to 8 |
| 60 s | 3,600 | 16,542 | 6 | 5 to 8 |
| 120 s | 7,200 | 32,620 | 7 | 5 to 9 |

Set the time with your interrupt and `depth` = 32, or with `jiffies` and a callback, as `example.c` does.

**By depth**, for beginners. `depth` = 1 looks at its own move and the captures after it, `depth` = 2 also at the reply. How strong these are was not measured. In 1,000 positions from games:

| `depth` | Median | 95% | Most |
|---|---|---|---|
| 1 | 0.2 s | 0.8 s | 3.0 s |
| 2 | 0.8 s | 2.7 s | 9.5 s |
| 3 | 2.1 s | 6.4 s | 35.5 s |

At such a level the core always answers the same game with the same moves. `nodes` beside `depth` keeps the longest searches short.

`RESULTS.md` has the matches that say how strong the core is.

## What a search reports, and uneven time

After each iteration, that is each depth completed, `best`, `score`, `nodes_done` and `depth_done` hold what the search would answer if it ended there. An interrupt may read them, for example to show the move it thinks of.

- **While the search runs, if `depth_done` is 0, leave the others alone**: there is none yet, or they are being written. If it is not 0, all four belong together.
- **After it has returned with status 0 all four are the final answer, whatever `depth_done` is.** It is 0 if the search ended before its first iteration did: with 10 nodes from the usual position the answer is g1f3, score 27, depth 0. `best` is 0 only if there is no legal move.
- The final answer may have a better move than the last report, with the same depth. So play `best` as it is after the return, not what you saw before.
- A move from the opening book comes with score, nodes and depth 0. That score is no evaluation, so do not show it as one; `nodes_done` = 0 with a move in `best` is how to tell.
- **Write 0 to `depth_done` before you call `search`** if an interrupt goes by it. In the first 2,100 cycles the depth of the search before is still there.
- `trouble` is not 0 while the score is falling: at that depth no move has yet reached the score expected. It is 0 when no search runs.

With this a host can stop early when nothing changes and think longer in trouble. In 2,000 games against the same core with even time, and slightly less time in all, this rule won 24 Elo (+10 to +38):

```c
static uint16_t usual, limit, old_best;     /* times in jiffies */
static int16_t old_score;
static uint8_t old_depth, same;

/* Just before caissa_search. */
void begin_uneven(uint16_t jiffies)
{
    usual = limit = jiffies;
    old_best = old_score = old_depth = same = 0;
    CAISSA->depth_done = 0;
}

/* In every interrupt while the search runs; if it says 1, call stop, and do not ask again.
 * now: the jiffies since the search began, and 8 more, which the search may need to end. */
uint8_t says_stop(uint16_t now)
{
    uint8_t depth = CAISSA->depth_done;

    if (depth && depth != old_depth) {      /* another iteration has ended */
        same = CAISSA->best == old_best ? same + 1 : 0;
        limit = usual;
        if (depth > 2 && (!same || CAISSA->score < old_score - 30)) limit = 2 * usual;
        else if (same >= 2 && now >= usual / 2) return 1;
        old_best = CAISSA->best;
        old_score = CAISSA->score;
        old_depth = depth;
    }
    if (CAISSA->trouble) limit = 2 * usual;
    return now >= limit;
}
```

A move takes up to twice the usual time. In those games `usual` was 0.897 of the even side's time, and then both used about the same. This is C to be read: as part of an interrupt it has to be in assembly, or apart from the core's zero page, like anything else there. It is the rule of `says_stop` in `tools/sim/core_sim.c`. The games were played shortly before the reports were made safe to read at any moment; `RESULTS.md` says why that did not change the result.

## The game: log, take-back, saving

`make` writes each move to `log`, if `log` is set and there is room: 2 bytes a half-move, so 600 bytes for 300. Set `log` and `log_max` before the first move. If one move finds no room, `take_back` gives status 3 until the next new position. It does so too while `log` is not set, and then changes nothing. You may move the log between calls, with its moves, but not change them. It must not lie in the core's memory or from `$D000` on.

`take_back` takes back one half-move; call it twice to give the player another try. It empties the table, so the next search does not depend on what was thought before.

**To save a game**, between calls:

1. the 4,096 bytes of working memory,
2. the 64 bytes of the parameter block,
3. the log, 2 * `log_count` bytes,
4. if you like, the table.

**To load it**, put these back and set the fields that the host writes again, `hook`, `log` and `log_max` among them. The image may be a fresh one from the disk, but it must be the same build. Without the table fill its memory with 0; the next moves may then differ from those the core would have played.

**To drop a game**, call `init`, `set_fen` or `set_board`. To leave your program, do nothing: the core has no interrupt, no open file and no vector to give back.

## Placing the engine when it is loaded

    make relocatable        # with BOOK=1 and TT_KB= if you like

makes `build/6502/caissa.rel`, the image and a table of the bytes in it that change with its addresses, and `build/6502/place.bin`, a routine that puts the image where you want it. Your program needs these two files, not llvm-mos. If you develop on another computer you can place it there instead:

    python3 tools/place.py build/6502/caissa.rel engine.bin 0x1000 0x7800 0x8800 0x02       # BASE WORK TT ZP

Both make, byte for byte, the image that the linker makes for the same addresses. It was compared for every page where the image can begin and for every `ZP` (`make test-place`). A search takes the same number of cycles everywhere, as in a linked image.

**In the C64.** `place.bin` is 376 bytes, works at any address, and is of no use any more when it has returned.

1. Load `caissa.rel` at BASE, but no higher than `$3100`, with the book `$2900`, while BASIC is switched in, and no higher than `$6100`, with the book `$5900`, while only BASIC is out: the file is longer than the image, 28,246 bytes, with the book 30,323, and must end before the ROM or the I/O. For a higher BASE load it lower, and the routine moves the image: with the book for BASE `$3800`, for example, at `$2800`, where it takes `$2800` to `$9E72`. All that it covers must be free until the routine has returned. Like `core.bin` it has no load address, so for `LOAD` put two bytes before it.
2. See that it is there: no error from `LOAD`, and `CAISSA` at `$20` from where the file begins. The routine does not look, and with a file that is damaged, cut short or two bytes off it writes anywhere and still says 0.
3. Fill in 16 bytes of zero page, anywhere from `$02` to `$FF`: where the file lies, BASE, WORK, TT, 2 bytes each, low byte first, and `ZP`, 1 byte. The other 7 are the routine's.
4. `JSR` to `place.bin` with the address of these bytes in X. A is 0 if the addresses are possible, and then the image is there.

The plan for BOS64: engine with book `$1000` to `$77FE`, working memory `$7800`, table `$8800`.

```
        ldx #8
1:      lda where,x
        sta $57,x               ; 16 bytes that nothing else uses now, an interrupt neither
        dex
        bpl 1b
        ldx #$57
        jsr place               ; place.bin
        cmp #0
        bne refused
        jsr $1000               ; init: the engine is there
        ...
where:  .word $1000             ; the file is loaded there
        .word $1000, $7800, $8800
        .byte $02
```

It takes 0.2 seconds if the file lies at BASE, and up to 1.4 if the image has to be moved. The two places may overlap.

| A | Refused, and nothing has changed but the 16 bytes |
|---|---|
| 1 | BASE, WORK or TT does not begin a page |
| 2 | `ZP` is below `$02` or above `$A7`: there have to be 89 bytes |
| 3 | something would touch `$0000`-`$01FF`, `$D000`-`$DFFF` or `$FF00`-`$FFFF` |
| 4 | image, working memory and table overlap |

`place.py` has the same numbers as exit codes, and 5 for a file, number or path that is wrong.

- Interrupts may go on, but must leave the 16 bytes, the file and the image alone, and may not call `stop` before the routine has returned.
- The file must be RAM that the processor sees. The new place may lie under a ROM, for it is only written to.
- The routine does not know where it lies itself, nor your program: keep both apart from the file and the new place.
- Fill in the 16 bytes and load the file again before you place it another time.

**Where the engine may lie.** What counts is what the processor sees **while a call runs**:

| Your program has switched in | `$01` | Image | WORK and TT |
|---|---|---|---|
| BASIC and KERNAL | `$37` | `$0200`-`$9FFF` | `$0200`-`$9FFF`, `$C000`-`$CFFF` |
| KERNAL | `$36` | `$0200`-`$CFFF` | `$0200`-`$CFFF` |
| neither | `$35` | `$0200`-`$CFFF` | `$0200`-`$CFFF`, `$E000`-`$FEFF` |

The placers refuse only what never works. **They do not know your ROMs, so the first two lines are for you to keep**, and so is a cartridge at `$8000`. Switch the ROMs out before a call and in again after it; the engine never touches `$01`. All three were tried in VICE, PAL and NTSC, with interrupts running.

- BASE goes up to `$7000`, with the book to `$6800`. Low down mind what KERNAL and BASIC keep up to `$03FF`, and the screen at `$0400`.
- **The image cannot lie under the KERNAL**: it is one piece of 24 KB, and there are 8. Only working memory and table can, and both together only with a table of 2 KB or none, for `$FF00` is closed: `WORK` `$E000` and `TT` `$F000`, for example.
- **Nothing lies in `$D000`-`$DFFF`**, although there is RAM: without I/O an interrupt could not reach the chips. Nothing lies in the page `$FF00` either, for the vectors are there.
- Without the KERNAL your program answers the interrupts: put your handlers' addresses at `$FFFE` and, for RESTORE, `$FFFA`, in RAM, before you switch the ROM out, with interrupts off meanwhile.
- `stop` is at BASE + `$18` everywhere. An interrupt needs nothing but `JSR` to it, for in a call the engine is visible, also when the interrupt comes through the KERNAL's `$0314`. An interrupt must not switch in a ROM over the engine and call `stop` then.

**Zero page.** The engine gives the 89 bytes back after each call, so they need not be free, but nothing that runs during a call may use them:

| During a call | Free, in one piece | `ZP` |
|---|---|---|
| The KERNAL's interrupt goes on, BASIC waits | `$02`-`$8F` | `$02` to `$37` |
| Only your own interrupt | all that it leaves alone, from `$02` on | up to `$A7` |
| BASIC and KERNAL both work | nothing: BASIC has `$02`-`$8F`, the KERNAL the rest but for `$FB`-`$FE` | |

**BOS64** has neither BASIC nor KERNAL, but its disk code has variables nearly everywhere from `$04` to `$FE`, not only up to `$5A`. By its documents of 2026-12-26 the longest piece that it leaves alone is 25 bytes, `$21`-`$39`, or 30, `$AB`-`$C8`, in a program that does not save files. So no `ZP` lets the disk code run during a search: it has to rest, and finds its bytes unchanged afterwards. `ZP` = `$78` (`$78`-`$D0`) is better there than `$02`: it leaves alone `$02`-`$3F`, `$70`-`$75` and `$FA`-`$FB`, where screen, keys and compiled programs have theirs, so an interrupt with those may go on. That is read, not tried.

## Building an image for other addresses

    make image IMAGE=build/mine BASE=0x0900 TT_KB=2 ZP=0x20 BOOK=1

makes `core.bin` and `core.sym` in `build/mine`. It needs llvm-mos (`MOS=` is its `bin` directory).

| Variable | Default | |
|---|---|---|
| `BASE` | `0x2000` | the image; begins a page |
| `WORK` | BASE + `0x6000`, with the book BASE + `0x6800` | working memory; begins a page |
| `TT` | WORK + `0x1000` | the table; begins a page |
| `TT_KB` | 4 | 4, 2 or 0. At equal nodes a node takes 1.8% longer with 2 and 3.9% longer with 0; what it costs in strength was not measured |
| `ZP` | `0x02` | first of the 89 bytes of zero page |
| `BOOK` | 0 | 1 adds an opening book, 2,047 bytes. It has one answer for each position, so it brings no variety, and in the match played for it it brought no strength |
| `ROMS` | 1 | 0 if your program has BASIC and KERNAL switched out during calls: then the linker refuses only what `place.py` does |
| `STORAGE_MOVES` | 448 | leave it |

The image takes 24,576 bytes, or 26,624 with the book, and must end below `$A000`. WORK and TT may also lie at `$C000` to `$CFFF`. The linker refuses whatever overlaps or lies under ROM or I/O.

**With the defaults of WORK and TT only a low BASE fits**, for all three lie one after the other below `$A000`:

| `BASE` up to | with the book | |
|---|---|---|
| `0x2000` | `0x1800` | nothing to give |
| `0x2800` | `0x2000` | with `TT_KB=2` |
| `0x3000` | `0x2800` | with `TT_KB=0`, or if you give TT, for example `TT=0xC000` |
| `0x4000` | `0x3800` | if you give WORK and TT; WORK alone is enough with `TT_KB=0` |

There is room for only one of WORK and a table of 4 KB at `$C000`. These work:

    make image IMAGE=build/mine BASE=0x2800 TT=0xC000 BOOK=1
    make image IMAGE=build/mine BASE=0x3800 WORK=0x2800 TT=0xC000 BOOK=1

The second is image `$3800` to `$9FFE`, working memory `$2800` to `$37FF`, table `$C000` to `$CFFF`, so `$0801` to `$27FF` is your program's.

A program in C that gets too long for the 6 KB below `$2000` puts its larger data at `$C000`, as `chess.c` does with the moves of the game, or takes a higher BASE.

In C define `CAISSA_BASE` as your BASE before you include the header. The example hosts are for the default addresses.

## From C and from BASIC

`example.c` is for `mos-c64-clang` of the llvm-mos SDK; the header was tried with no other compiler. Each call is a function that sets its input and returns the status:

```c
CAISSA->nodes = 1000;
if (caissa_init() == CAISSA_DONE && caissa_search() == CAISSA_DONE) caissa_make(CAISSA->best);
```

The offsets of the fields are checked when it compiles. The program must end below BASE; the `Makefile` shows how to let the linker watch that.

In BASIC, `POKE 55,0:POKE 56,32:CLR` keeps BASIC below `$2000`. A `LOAD` in a program starts it again from its first line, so `example.bas` looks for the name of the core first. Read the drive number into a variable before `LOAD`: `LOAD"CORE",PEEK(186),1` looks for a tape, for BASIC sets that byte to 1 before it reads it.

`python3 tests/vice_check.py` runs both hosts in VICE, PAL and NTSC, and compares every result with the model.
