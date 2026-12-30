# A whole game

How to build a program that plays chess with Caissa, one part after the other. Begin with [GETTING-STARTED.md](GETTING-STARTED.md); [API.md](API.md) has every detail of the calls that are used here.

**The engine is only about chess.** Everything else is the business of your program:

| The engine | Your program |
|---|---|
| position, rules, legal moves | board, pieces and sounds |
| finding a move, within the limits you give | keys, joystick and mouse |
| check, mate, every draw, who has won | clocks, and what a level is |
| the moves of the game, and taking them back | who plays which side: person, computer or another machine |
| a move as text | menus, languages, colours |
| telling you what happens | disk, printer, **network** |

It draws nothing, reads no keys and no clock, calls neither KERNAL nor BASIC, and has no interrupt.

The assembly here is ACME, and comes from two programs that you can run: `examples/game.a`, a whole game with the plainest screen that will do, and `examples/placed.a`, which has the engine higher up, so that more room is left. The C comes from `examples/chess/chess.c`, the game `CHESS` on the disk.

<!-- archive acme x64sc -->
```sh
acme -I build/6502 -f cbm -o game.prg examples/game.a
x64sc -autostartprgmode 1 -autostart game.prg
```

In the parts from `game.a` every name that does not begin with `caissa_` or `CAISSA_` is its own. These are its constants:

<!-- examples/game.a -->
```
GETIN   = $ffe4                         ; of the KERNAL
SETLFS  = $ffba
SETNAM  = $ffbd
LOAD    = $ffd5
SAVE    = $ffd8
KEYS    = $c6                           ; how many keys wait
IRQ     = $0314

SCREEN  = $0400
COLOURS = $d800
COLOUR  = $0286                         ; that of letters
DRIVE   = $ba                           ; the drive that this program came from
F1      = $85                           ; F1 F3 F5 F7 F2 F4 F6 F8, in this order
```

`NONE` is `$FF`. On a Plus/4 the same source has other constants, from `platforms/plus4/game.a`. Its variables are at its end. `obey`, `set_level`, `take_key`, `message`, which prints a text, and `show_move`, which prints `caissa_text`, are routines.

For another assembler the code differs in this:

| | ACME | KickAssembler | ca65 |
|---|---|---|---|
| names of the interface | `!source "caissa.a"` | `#import "caissa.asm"` | `.include "caissa.inc"` |
| a constant | `BASE = $2000` | `.const BASE = $2000` | `BASE = $2000` |
| bytes, words | `!byte`, `!word` | `.byte`, `.word` | `.byte`, `.word` |
| a binary file | `!binary "core.bin"` | `.import binary "core.bin"` | `.incbin "core.bin"` |
| next `+`, last `-` | `bne +`, `bne -` | `bne !+`, `bne !-`, with the labels `!:` | `bne :+`, `bne :-`, with the labels `:` |
| comment | `;` | `//` | `;` |

`first.a`, `first.asm` and `first.s` in `examples/` are one program in all three.

## Where it lies in memory

The engine needs an NMOS 6502, 6510 or 8500, for it uses undocumented opcodes, and this memory:

| Address | Bytes | |
|---|---|---|
| `$0002`-`$005A` | 89 | zero page, only while a call runs |
| `$2000`-`$7FFF` | 24,576 | the image: code and tables. With the opening book it is 26,623 bytes and ends at `$87FE`, and then the next two have to lie elsewhere |
| `$8000`-`$8FFF` | 4,096 | working memory. It holds the game between calls |
| `$9000`-`$9FFF` | 4,096 | table of positions already searched. 2 KB or none is possible |

So with the usual addresses `$0801` to `$1FFF` and `$C000` to `$CFFF` are yours, and the KERNAL stays where it is. If your program needs more, [another map](#at-other-addresses) leaves it `$0801` to `$3FFF`.

- **All of it must be RAM that the processor sees during a call**: not under BASIC, KERNAL or I/O while these are switched in. The engine never touches `$01`.
- **It cannot run from a ROM or a cartridge**: it writes into its own image, that is the parameter block, operands of its own instructions, and 128 bytes at BASE + `$3800`. Nothing of that but the parameter block has to be kept between calls.
- Outside its memory and what you point it to it reads nothing from `$A000` on but the byte at `$B7A0`, and one more below `$C000` if the zero page begins at `$79` to `$98`. It ignores both.
- A program in C that gets too long for the 6 KB below `$2000` puts its larger data at `$C000`, as `chess.c` does.

### The zero page

While a call runs, `$02` to `$5A` are the engine's. **An interrupt, the tick and the callback must use nothing there.** The rest of the zero page stays yours, and after the call and in every event but the tick those 89 bytes are yours again, unchanged.

- **The KERNAL's interrupt may go on**: its variables begin at `$90`.
- **Compiled C works in the zero page too.** So write interrupts and the tick in assembly, as `chess.c` does; everything else may be in C. Or place the engine with a ZP that your compiler leaves alone, which was not tried.
- **Compilers put variables there**, llvm-mos unless you give it `-mlto-zp=0`. A log, a FEN or a counter that lands in the engine's bytes is lost.

### RUN/STOP with RESTORE

These keys make the KERNAL go to BASIC at once, also in the middle of a call. The engine's bytes are then in the zero page, and yours are lost. `SEI` does not hold it off. So point the vector at `$0318` to an `RTI` while the engine works. `game.a` does it for good at its start, by the low byte alone:

<!-- examples/game.a -->
```
        lda #$c1                        ; RESTORE does nothing: the low byte of the KERNAL's RTI at $FEC1
        sta $0318
```

The KERNAL's own address is `$FE47`, and there is an `RTI` at `$FEC1` (KERNAL 901227-03). In BASIC `POKE 792,193` does it, and `POKE 792,71` undoes it. If RUN/STOP is down when the call returns, BASIC breaks off before that second POKE, and RESTORE stays off until you type it.

**That is right only while the vector holds the KERNAL's own address.** If a cartridge, a fastloader or a monitor has moved it, set both bytes to an `RTI` of your own, best while nothing can cause an NMI: RESTORE may come between the two writes. RESTORE alone and RUN/STOP alone do no harm.

## Setting up

Clear the limits and flags, say where your hook and the log of the moves are, and begin a game:

<!-- examples/game.a -->
```
        jsr caissa_reset                ; in case an earlier run was broken off
        ldx #<(caissa_depth - caissa_flags)
        lda #0
-       sta caissa_flags,x              ; no book, no limits
        dex
        bpl -
        lda #<hook
        sta caissa_hook
        lda #>hook
        sta caissa_hook+1
        lda #<log
        sta caissa_log
        lda #>log
        sta caissa_log+1
        lda #<LOG_MAX
        sta caissa_log_max
        lda #>LOG_MAX
        sta caissa_log_max+1
```

Then `jsr caissa_new_game`. In C, from `chess.c`:

<!-- examples/chess/chess.c -->
```c
    CAISSA->hook = hook;
    CAISSA->log = LOG;
    CAISSA->log_max = LOG_MAX;
    CAISSA->flags = CAISSA->jiffies = CAISSA->nodes = CAISSA->depth = 0;     /* `tick` ends every search */
    caissa_new_game();
```

If you have loaded the engine from a file of its own, look for its name before the first call. The 7 bytes at BASE + `$20` have to be `$43 $41 $49 $53 $53 $41 $02`: CAISSA in ASCII, and the version of the interface. In C that is `caissa_is_loaded()`.

**Another position** than the usual one: write the address of a FEN to `caissa_in` and call `caissa_from_fen`, or that of 70 bytes and call `caissa_from_board`. [Both formats](API.md#positions) have their rules; mind that a FEN is ASCII with small letters. Status 1 means that the position is refused, and then there is none.

**To drop a game** begin another one. To leave your program do nothing: the engine has no interrupt, no open file and no vector to give back.

## The hook: what the engine tells you

You give commands. The engine calls one routine of yours, the hook, whenever something has happened, with the number of an event in A. Three rules:

1. In an event draw what you like: the zero page is yours. But give no command. The next one comes when the last has returned. Only `move_now`, `cancel`, `reply`, `write_text` and `read_text` may be called from the hook.
2. The **tick**, event 0, is like an interrupt: it has to be quick, uses nothing of `$02` to `$5A`, and answers in A.
3. Do nothing for an event that you do not know.

All numbers are even, so a table does it:

<!-- examples/game.a -->
```
hook:   cmp #events_end - events        ; a later engine may have more events
        bcs +
        tax
        lda events+1,x
        pha
        lda events,x
        pha
        txa                             ; A is 0 for the tick
+       rts
events: !word tick-1, nothing-1, info-1, info-1, hinted-1
        !word moved-1, unmoved-1, position-1, turn-1, game_over-1, nothing-1
events_end:
```

[The list of events](API.md#the-hook) says what each has for you. In C all events but the tick can go to a function:

<!-- examples/chess/chess.c -->
```c
void hook(void);
__asm__(
    "        .text\n"
    "hook:   tax\n"
    "        beq tick\n"
    "        jmp heard\n"                      /* all else is in C */
```

### Drawing a move

`move` and `unmove` have all squares that change: the two of the move, the one where a piece was taken, which is another one in an en passant capture, and the two of the rook in castling. The five bytes lie side by side, and `$FF` is none:

<!-- examples/game.a -->
```
; A move there or back: draw what has changed. taken_at, rook_from, rook_to, from and to lie one after the other.
draw_move:
        ldx #<(caissa_to - caissa_taken_at)
-       lda caissa_taken_at,x
        bmi +                           ; $FF: nothing taken, no castling
        stx count
        jsr draw_square
        ldx count
+       dex
        bpl -
        rts
```

`draw_square` looks up the piece in the engine's board. The address of the board is at BASE + `$3d`, which has no name in `caissa.a`, and stays the same:

<!-- examples/game.a -->
```
board   = CAISSA_BASE + $3d             ; the address of the 64 squares is here
```

<!-- examples/game.a -->
```
; In: A = the square, 16 * rank + file.
draw_square:
        pha
        tay
        lda board
        sta squares
        lda board+1
        sta squares+1
        lda (squares),y                 ; 0 nothing, 1 to 6 White's, 9 to 14 Black's
        tax
        lda letters,x
```

In the event `position` draw all 64. In C a piece is `caissa_piece_at(square)`:

<!-- examples/chess/chess.c -->
```c
    draw_square(CAISSA->from);
    draw_square(CAISSA->to);
    if (CAISSA->taken_at != CAISSA_NONE) draw_square(CAISSA->taken_at);     /* not `to` when a pawn is taken en passant */
    if (CAISSA->rook_from != CAISSA_NONE) {                                 /* castling */
        draw_square(CAISSA->rook_from);
        draw_square(CAISSA->rook_to);
    }
```

### The move as text

In the event `move` the text is the usual notation: `Nbxd2+`, `O-O-O`, `bxc8=Q#`. It needs small letters on the screen: `bxc3` is a move of a pawn, `Bxc3` one of a bishop. With capitals only, as the C64 begins, call `caissa_write_text`. It writes `e2e4` or `e7e8q`, small letters in ASCII, and `show_move` of `game.a` clears the upper bits of the letters: on the screen that is `E2E4`.

### Whose turn, and how it ends

`turn` says who is to move, and `game_state` = 1 that this side is in check. `gameover` has `result`, who has won, and `game_state`, why. That is every end there is: mate, stalemate, the third repetition, fifty moves, nobody can mate, and what you have said yourself. You have to test nothing. One rule is left to you: `flag` is always a loss, also against a bare king, where the laws of chess give a draw. A program that wants this looks at the board and calls `draw` instead.

<!-- examples/game.a -->
```
        ldx caissa_result               ; 1 White has won, 2 Black, 3 a draw
        lda results_low-1,x
        ldy results_high-1,x
        tax
        lda #13
        jsr print
        ldx caissa_game_state           ; 2 to 9: why
        lda reasons_low-2,x
        ldy reasons_high-2,x
        tax
        jmp message
```

The tables have a text for each [number](API.md#game_state-and-result). After the end `play`, `go` and `hint` answer 6. Only a new game or `back` goes on.

## The loop: one command after the other

All commands are given in one place. An interrupt or the tick never gives one: it only leaves a wish, and ends the search if one runs.

<!-- examples/game.a -->
```
loop:   sei
        lda wish                        ; of the interrupt or the tick
        ldx #0
        stx wish
        cli
        tax
        beq +
        jsr obey
        jmp loop
+       lda caissa_result
        bne person                      ; the game is over
        jsr is_computers_turn
        beq person
        jsr set_level
        inc searching
        jsr caissa_go
        dec searching
        jmp loop

person: jsr think_ahead
-       lda wish
        bne loop
        jsr GETIN
        cmp #0
        beq -
        jsr take_key
        jmp loop
```

`obey` goes to the routine for the wish, by a table.

`caissa_side` and a table of yours say who has to move, and **that is all there is to the modes of a game**. The engine does not ask who plays: `play` and `go` are for whichever side is to move.

- **Two people**: only `play`. The engine is the referee, no search runs, and an image without a table will do.
- **A person and the computer**, of either colour, and you may change it in the middle of a game.
- **The computer against itself**: write the limits of its side before each `go`. Both share one table, so what one has thought helps the other.

In C the same loop is the end of `chess.c`:

<!-- examples/chess/chess.c -->
```c
        uint8_t key = wish;

        wish = 0;
        if (key) {
            obey(key);
```

## The player's move

Write the text that was typed, `E2E4` or `E7E8Q` with a 0 behind it, to `caissa_text`. `read_text` turns it into `from`, `to` and `promotion`, and `play` plays it if it is legal. If your player points at squares, write the three yourself: `promotion` 0, and [a square](API.md#squares-and-moves) is 16 * rank + file.

<!-- examples/game.a -->
```
        jsr caissa_read_text            ; from text to from, to and promotion
        bne no_move
        jsr caissa_play
        beq +
        cmp #CAISSA_WHICH_PIECE
        bne no_move
        ldx #<which_text
        ldy #>which_text
        jsr message
-       lda wish                        ; a clock may fall meanwhile
        bne +
        jsr GETIN
        ldx #CAISSA_Q
--      cmp pieces-CAISSA_N,x
        beq ++
        dex
        cpx #CAISSA_N
        bcs --
        bcc -                           ; always
++      stx caissa_promotion            ; from and to are still there
        jsr caissa_play
+       rts
no_move:
        ldx #<wrong_text
        ldy #>wrong_text
        jmp message
```

- **An illegal move** answers 2, and nothing has changed.
- **Castling** is the move of the king by two files, `E1G1`. **En passant** is the move of the pawn. Neither needs anything special.
- **Promotion**: if a pawn reaches the last rank and `promotion` is 0, the answer is 7. Ask for the piece, write it, and call `play` again. It is 2 knight, 3 bishop, 4 rook, 5 queen.
- **To show where a piece can go**, write its square to `caissa_from` and call `caissa_targets`: `caissa_count` squares, 1 byte each, from the address in `caissa_list`.

## The engine's move

Write the [limits](API.md#limits) and call `caissa_go`. The move is played when it returns, and your hook has drawn it.

### By time

`depth` = 32 is as good as no limit, and your clock ends the search with `move_now`. `game.a` hangs its interrupt before that of the KERNAL, which comes 60 times a second:

<!-- examples/game.a -->
```
        sei
        lda IRQ
        sta old_irq
        lda IRQ+1
        sta old_irq+1
        lda #<interrupt
        sta IRQ
        lda #>interrupt
        sta IRQ+1
        cli
```

The interrupt works with three variables of the program, none in the zero page:

- `time`: the jiffies that are left for this move, or 0 if nobody counts;
- `now`: not 0 if the search has to move;
- `wish`: what the loop has to do next, a function key or a clock that has fallen, or 0.

Before each `go` the program writes `time`. First it drops what is left of the last search:

<!-- examples/game.a -->
```
; An order for the last search is not for the next one.
no_time:
        sei
        lda #0
        sta time
        sta time+1
        sta now
        cli
        rts
```

The interrupt counts `time` down, and gives the order:

<!-- examples/game.a -->
```
+       lda time                        ; for this move
        ora time+1
        beq +
        lda time
        bne ++
        dec time+1
++      dec time
        lda time
        ora time+1
        bne +
        inc now

+       lda now
        beq +
        jsr caissa_move_now
        bne +                           ; 9, too early: again in the next interrupt
        sta now
+       lda wish
        beq +
        jsr caissa_cancel
+       jmp (old_irq)
```

- **Repeat `move_now` until it answers 0.** In the first moments of `go` it answers 9: too early for this search.
- **Clear an old order before each `go`**, as `no_time` does. `move_now` itself leaves nothing behind when no search runs.
- The interrupt changes nothing in the zero page. `move_now` and `cancel` change A and flags only.
- `caissa_cancel` for a wish may be called in every interrupt. If no search runs it does nothing. If a search gets both orders, `cancel` wins, in whatever order they come.
- **`go` answers 0 if it was cancelled, too.** `caissa_why` is 6 then, and no move was played.

In 200 positions from games, without screen and interrupts:

| Time | Jiffies | Nodes | Depth | Depth in 90% of the positions |
|---|---|---|---|---|
| 5 s | 300 | 1,453 | 4 | 2 to 6 |
| 30 s | 1,800 | 8,338 | 5 | 4 to 8 |
| 60 s | 3,600 | 16,542 | 6 | 5 to 8 |
| 120 s | 7,200 | 32,620 | 7 | 5 to 9 |

[RESULTS.md](RESULTS.md) has the matches that say how strong the engine is.

Without an interrupt of your own the tick can look at the clock. It returns 1 when the time is up, as [the tick of `chess.c`](#from-a-key) does, or it returns A = 0 with the time in X and Y, and `jiffies` is the limit.

### By depth, for beginners

`depth` = 1 looks at its own move and the captures after it, `depth` = 2 also at the reply. How strong these are was not measured. In 1,000 positions from games:

| `depth` | Median | 95% | Most |
|---|---|---|---|
| 1 | 0.17 s | 0.76 s | 2.98 s |
| 2 | 0.82 s | 2.74 s | 9.51 s |
| 3 | 2.09 s | 6.42 s | 35.45 s |

At such a level the same game always gets the same answers. A limit of time or of `nodes` beside `depth` keeps the longest searches short.

### By a tournament clock

A game in ten minutes needs a share of the clock for each move, and a reserve that is never planned. In `game.a` the share is a 32nd:

<!-- examples/game.a -->
```
; A share of the clock: (what is left - RESERVE) / 32, at least 1.
by_clock:
        lda #32
        sta caissa_depth
        lda caissa_side
        lsr
        lsr
        tax
        sei                             ; the interrupt counts both
        lda clock,x
        sec
        sbc #RESERVE
        sta time
        lda clock+1,x
        sbc #0
        bcs +
        lda #0
        sta time
+       ldy #5
-       lsr
        ror time
        dey
        bne -
        sta time+1
        ora time
        bne +
        inc time
+       cli
        rts
```

**The reserve is there because no order is obeyed at once.** After `move_now` the search may go on for 100,000 cycles, in a rare position for 340,144, the most that was measured, and then the move is played: see [Longest times](API.md#longest-times). `RESERVE` is one second here. Without a gain of time for each move a player who has only seconds left will lose on time all the same.

Which clock runs is known in the event `turn`, and none does after `position` and `gameover`. When one has fallen, the interrupt notes whose it was, at once: by the time the loop reads the wish, the move may be played and the other side to move. A new game stops the clock first and then drops the wish: a clock may have fallen while the disk was loading, and that must not end the game that was loaded.

<!-- examples/game.a -->
```
        ldx running                     ; 0 White's clock, 2 Black's
        bmi +
        lda clock,x
        bne ++
        dec clock+1,x
++      dec clock,x
        lda clock,x
        ora clock+1,x
        bne +
        stx loser                       ; noted now: when the loop reads it the other side may be to move
        lda #NONE
        sta running
        lda #CAISSA_FLAG_FELL
        sta wish
```

<!-- examples/game.a -->
```
flag_fell:
        lda caissa_result               ; the last move may have been mate
        bne +
        lda loser
        asl
        asl
        sta caissa_side
        jmp caissa_flag
```

### With the opening book

Take the engine from `build/6502-with-book`, and set bit 0 of `caissa_flags`. `why` is 5 when a move came from the book. It has one answer for each position, so it brings no variety, and in the match played for it it brought no strength.

## Showing what it thinks

The event `info` comes when the best move or the depth is another one. **Draw `bestmove` in the same way**: the move that is played in the end may be better than that of the last `info`. The table of `game.a` has the same routine for both:

<!-- examples/game.a -->
```
info:   lda ahead                       ; it would be a hint
        bne +
        lda caissa_depth_done
        ora #$30
        cmp #$3a
        bcc ++
        lda #'+'
++      sta SCREEN + 40*12 + 10
        jsr caissa_write_text
        lda #12
        jmp show_move
```

(`ahead` keeps it quiet while the engine [thinks on the player's time](#thinking-on-the-players-time).) The score is for the side that thinks, with [mates above 20000](API.md#score). In C:

<!-- examples/chess/chess.c -->
```c
    if (size > 20000) {
        print(score < 0 ? "MATED IN " : "MATE IN ");
        print_number((CAISSA_MATE - size + 1) / 2);
    } else {
        put(score < 0 ? '-' : '+');
        print_number(size / 100);
        put('.');
        put('0' + size / 10 % 10);
        put('0' + size % 10);
    }
```

**The ticks cost time**: with a hook a search takes 8.5% longer in the mean, and up to 14% in a tiny position. If you want that back, see [Without ticks](API.md#without-ticks).

## Ending a search

| You want | Call | From |
|---|---|---|
| the move now | `caissa_move_now` | an interrupt, or an event |
| the move now | return something else than 0 | the tick |
| no move at all | `caissa_cancel` | an interrupt, the tick, or an event |

### From a key

The tick comes many times a second, so it can read the keys. **But only while `go` or `hint` runs**: `caissa_back` sends ticks, too, and a key that is read there is lost. So the loop sets `searching` around these two calls and nothing else:

<!-- examples/game.a -->
```
; In the middle of a search: only A, X and Y, and nothing of $02 to $5A.
tick:   lda searching                   ; caissa_back has ticks, too: then the keys wait for the loop
        beq go_on
        lda KEYS
        beq go_on
        lda ahead                       ; on the player's time any key ends it, and stays for the loop
        bne stop_it
        jsr GETIN
        cmp #' '
        beq answer                      ; not 0: the move is played now
        cmp #F1
        bcc go_on                       ; a move that is typed too early does nothing
        cmp #F1 + 8
        bcs go_on
        sta wish
stop_it:
        jmp caissa_cancel               ; answers 0
go_on:  lda #0
answer: rts
```

SPACE ends the search, and the move is played. A function key leaves a wish and cancels, and the loop obeys it. **All other keys are dropped**: a person types the next move too early, and its letters must not be commands. The KERNAL's `GETIN` needs nothing from `$02` to `$8F` for this.

The tick of `chess.c` does the same, and looks at the KERNAL's clock:

<!-- examples/chess/chess.c -->
```c
    "tick:   lda searching\n"                  /* `back` has ticks, too: then the keys wait for the loop */
    "        beq 1f\n"
    "        lda 0xC6\n"                       /* how many keys wait */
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

### From C

In an event, but not in the tick, `caissa_move_now()` and `caissa_cancel()` can be called from C. `first.c` stops at the third depth:

<!-- examples/first.c -->
```c
__attribute__((used)) void heard(uint8_t event)
{
    if (event == CAISSA_EVENT_INFO && CAISSA->depth_done >= 3) caissa_move_now();
}
```

In assembly within C the address of a call is `CAISSA_ASM(CAISSA_CANCEL)`, as in the tick above.

## Hints

Write the limits and call `caissa_hint`. It thinks like `go`, and plays nothing. The event `hint` has the move in `from`, `to` and `promotion`; after `cancel` too, so look at `why` first if you do not want that.

## Thinking on the player's time

While a person thinks, let the engine look for a hint that nobody sees. What it has thought stays in the table, and its next search is faster for it. The first key ends it, and waits in the queue for the loop:

<!-- examples/game.a -->
```
; While a person thinks and the computer has the other side. It ends with the first key, or at depth 32.
think_ahead:
        lda caissa_result
        bne +
        lda computer
        eor computer+1
        beq +                           ; nobody to think for
        lda KEYS
        bne +
        jsr no_time
        lda #32
        sta caissa_depth
        sta ahead
        inc searching
        jsr caissa_hint
        dec searching                   ; 0 again
        lda #0
        sta ahead
+       rts
```

Do not play a guessed move and take it back instead: `back` empties the table. The engine can do that itself:

### Thinking about the answer

`ponder` takes the move that the engine expects of the other side, and thinks about the answer to it. If that move comes, the time until then was won. It is for a hook with ticks:

1. The other side is to move, and no move has come: set the limits as for `go`, and call `ponder`.
2. When the move is there, write `from`, `to` and `promotion` and call `reply`, in the tick or in an interrupt.
3. If `reply` answers 0, the engine expected this move and goes on thinking. Its time begins here: `jiffies` count from now on, and if you stop it yourself, so do you.
4. If `reply` answers 9 or 10, keep the move.
5. When `ponder` returns 0, both moves have been played, with their events. If it returns 10, nothing has: call `play` with your move, if you have one, and then `go`. If you have none yet, wait for it; you may call `hint` meanwhile, as above.

- **The other's move is heard late.** Its event `MOVE` comes when the engine has found the answer, not when you called `reply`. Show the move yourself before that, if you want to.
- **The board has the expected move on it** while the search runs, so do not draw from it in a tick.
- `cancel` ends it at any time, and nothing has been played then, not even a move that was right. `move_now` does the same before the move has come; after it the answer is played.
- `nodes` count from the beginning. With `NO_TICK`, `jiffies` do as well.
- `best`, `score` and the others are those of this search afterwards, as after `hint`.
- With the opening book in use it returns at once if the book has an answer to the expected move.

No example of this repository does it yet.

## Taking back

`caissa_back` takes back one half-move. Against the computer call it twice, so that the player is to move again:

<!-- examples/game.a -->
```
; Against the computer its move and the player's.
take_back:
        jsr caissa_back
        bne +
        lda caissa_number
        ora caissa_number+1
        beq +
        jsr is_computers_turn
        beq +
        jmp caissa_back
+       rts
```

**The last move** is another one now, and `unmove` does not say which: it has the move that was taken back. Look into [the log](API.md#the-log), where a move is 2 bytes:

<!-- examples/game.a -->
```
; The last move that is still in the log, or nothing.
last_move:
        lda caissa_log_count
        ora caissa_log_count+1
        bne +
        ldx #<empty_text
        ldy #>empty_text
        lda #11
        jmp print
+       lda caissa_log_count            ; pointer = log + 2 * log_count - 2
        asl
        sta pointer
        lda caissa_log_count+1
        rol
        sta pointer+1
        clc
        lda pointer
        adc #<(log - 2)
        sta pointer
        lda pointer+1
        adc #>(log - 2)
        sta pointer+1
        jsr get_move
        jsr caissa_write_text
        lda #11
        jmp show_move
```

<!-- examples/game.a -->
```
; From the 2 bytes at pointer to from, to and promotion, which is 0 for a queen and in a move that is no promotion.
get_move:
        ldy #0
        lda (pointer),y
        sta caissa_from
        iny
        lda (pointer),y
        and #$77
        sta caissa_to
        lda (pointer),y
        and #$88
        ldx #CAISSA_R
-       cmp codes-CAISSA_N,x
        beq +
        dex
        cpx #CAISSA_N
        bcs -
        ldx #0
+       stx caissa_promotion
        rts
codes:  !byte CAISSA_KNIGHT, CAISSA_BISHOP, CAISSA_ROOK
```

The log does not tell a new queen from a move without a promotion, so that move is shown as `e7e8`.

- It needs [the log](API.md#the-log): 2 bytes a half-move, 600 for a game of 300.
- It sends ticks. Their answer means nothing there, and the tick [must leave the keys alone](#from-a-key).
- It takes time, 1,502,063 cycles after 300 half-moves, a little over 1.5 seconds, for the game is played again from its start.
- It also undoes the end of a game. **After `resign`, `draw` or `flag`** it takes the last move with it, and leaves it in `from`, `to` and `promotion`: call `play` with them as they are. `last_move` above writes to all three, so keep them first. If no move has been played, `back` answers 3, and only a new game goes on.

## Resigning, and agreeing on a draw

`resign` is for the side to move. If the other one gives up, write it to `caissa_side` first. Here the loser is always a person:

<!-- examples/game.a -->
```
; A person gives up, also while the computer thinks. Between two computers nobody does.
resign: jsr is_computers_turn
        beq +
        lda computer
        and computer+1
        bne ++
        lda caissa_side
        eor #CAISSA_BLACK
        sta caissa_side
+       jmp caissa_resign
++      rts
```

`caissa_draw` ends the game when both agree. The engine itself never resigns and offers nothing: look at `score` if your program shall.

## Saving and loading

**Save the moves.** They are in `log` as 2 bytes each, and `log_count` says how many. That is a small file, which any version of the engine can read. `game.a` has the count right before the log, so that it is one piece for the KERNAL's `SAVE`.

To load a game, begin a new one and play each move of the file. This also proves that they are legal. Read the file to another place than the log, for a damaged one must not get there. The hook is off meanwhile, and the position is drawn at the end:

<!-- examples/game.a -->
```
replay: lda #0
        sta caissa_hook+1               ; the hook is off
        jsr new_game
        lda #<(loaded + 2)
        sta pointer
        lda #>(loaded + 2)
        sta pointer+1
-       lda loaded
        ora loaded+1
        beq +                           ; A = 0: all are played
        jsr get_move
        lda caissa_promotion
        bne ++
        lda #CAISSA_Q                   ; it does no harm in a move that is no promotion
        sta caissa_promotion
++      jsr caissa_play
        bne +
        lda loaded
        bne ++
        dec loaded+1
++      dec loaded
        lda pointer
        clc
        adc #2
        sta pointer
        bcc -
        inc pointer+1
        bne -                           ; always
+       pha
        lda #>hook
        sta caissa_hook+1
        jsr position
        lda caissa_result
        bne +
        jsr turn
        jmp ++
+       jsr game_over
++      pla
        rts
```

`get_move` is that of [taking back](#taking-back).

A game that did not begin with the usual position needs its FEN in the file, too. Clocks and levels are yours to save.

**Or save the memory**, which loads at once, but only into the same build at the same addresses. Between calls save the 4,096 bytes of working memory, the 64 bytes of the parameter block and the log, and if you like the table. Put them back, and write again what you write into the block, `hook`, `log` and `log_max` among it. The image may be a fresh one. Without the table fill its memory with 0; the next moves may then differ from those the engine would have played. No program here does this; the tests of the engine do.

## Two machines

The engine knows nothing of a network, but it is a good referee for both sides. Each machine runs its own.

1. In the event `move` send the 9 bytes from `caissa_from` on: `from`, `to`, `promotion`, `number` and `check`. Send those of your own player only, not those that came from outside.
2. On the other side write the first three to its block and call `play`. It judges them like any move, and refuses a wrong one without changing anything.
3. Then `number` and `check` have to be the same on both sides. If not, the games have come apart.

`check` depends on the position alone, that is pieces, side to move, castling and a possible en passant capture. It is the same at every address and in every build of this version. It is no protection against somebody who wants to cheat. If the line was lost, send the log, and use `replay`. No program with a network was tried.

## If your program is broken off

A command that never returns, because of RUN/STOP with RESTORE or because the hook or an interrupt has set the stack back, leaves the engine busy: every further command answers 8. **Call `caissa_reset`** then. Call it at the start of your program, too, as above; if nothing was broken off it changes nothing.

- Call it only when no call runs any more, so never from the hook or an interrupt that goes back to one.
- After it `callback` is yours again, no order waits, and a new game works.
- **The game goes on** if the hook broke off in any event but tick, thinking and info. A command that had said `move` or `unmove` has played it or taken it back; in `bestmove` the move is not played yet.
- Everywhere else the position is lost, `valid` is 0, and the other commands answer 4. The moves are still in `log`: copy them, and `replay` as many as `number` says. If the program was broken off at the one instruction where half-move 256 is counted, `number` is 0: if in doubt trust your own count of the events `move`.
- Your own bytes in the engine's zero page are lost, unless it was in an event.
- It also repairs the engine after a call of the bare core that was broken off, but does not know of it: set up a position then.

## At other addresses

The usual image is for `$2000`. At another place a search takes the same number of cycles. BASE is the image, WORK the working memory, TT the table, and each begins a page. These maps are ready to use:

| Switched in during a call | `$01` | BASE | WORK | TT | Yours |
|---|---|---|---|---|---|
| BASIC and KERNAL, the usual image | `$37` | `$2000` | `$8000` | `$9000` | `$0801`-`$1FFF`, `$C000`-`$CFFF` |
| **KERNAL** | `$36` | `$4000` | `$A000` | `$B000` | `$0801`-`$3FFF`, `$C000`-`$CFFF` |
| KERNAL, engine with the book | `$36` | `$3800` | `$A000` | `$B000` | `$0801`-`$37FF`, `$C000`-`$CFFF` |
| [neither](#ram-under-the-kernal) | `$35` | `$6000` | `$C000` | `$E000` | `$0801`-`$5FFF` |

**The second is the one for a larger game.** Only BASIC is out, so the KERNAL's interrupt, `GETIN`, the disk and a clock of your own work as before.

### Placed by your program

`caissa.rel` is the engine for any address, and `place.bin` a routine of 376 bytes that puts it there. It works at any address itself, and is of no use any more when it has returned. `examples/placed.a` has both in its own file, and uses the second map:

<!-- archive acme x64sc -->
```sh
acme -I build/6502 -f cbm -o placed.prg examples/placed.a
x64sc -autostartprgmode 1 -autostart placed.prg
```

1. Bring `caissa.rel` into memory, at BASE if it fits there, by `!binary` as here or by a `LOAD` of its own. **While `place` runs, the file must be RAM that the processor sees.** It has 28,355 bytes, with the book 30,432. So it begins no higher than `$3100`, with the book `$2900`, while BASIC is switched in, and no higher than `$6100`, with the book `$5900`, while only BASIC is out. For a higher BASE put it lower, and the routine moves it: with the book for BASE `$3800`, for example, at `$2800`, where it takes `$2800` to `$9EDF`.
2. Switch BASIC out, if the map says so. That may come after loading: `LOAD` writes to the RAM under BASIC in any case. Here the file reaches to `$AE55`, and is loaded and started from BASIC like any other.
3. Fill in 16 bytes of zero page, anywhere from `$02` to `$FF`: where the file lies, BASE, WORK, TT, 2 bytes each, and ZP, the first of the engine's 89 bytes, 1 byte. The other 7 are the routine's.
4. `JSR` to it with the address of these bytes in X. A is 0 if the addresses are possible, and then the image is there.

<!-- examples/placed.a -->
```
        lda #$36                        ; BASIC out, KERNAL and I/O in
        sta $01

; ---- placing ----

        ldx #where_end - where - 1
-       lda where,x
        sta $57,x                       ; $57 to $66: 16 bytes that nothing else uses now, an interrupt neither
        dex
        bpl -
        ldx #$57
        jsr place
        cmp #0
        bne failed                      ; these addresses are not possible
```

<!-- examples/placed.a -->
```
place:  !binary "place.bin"             ; of no use any more when it has returned

where:  !word CAISSA_BASE               ; the file lies there
        !word CAISSA_BASE, WORK, TT
        !byte ZP
where_end:
```

<!-- examples/placed.a -->
```
        * = CAISSA_BASE
        !binary "caissa.rel"
```

From here on all is as with the usual image. An interrupt of the program ends the search, with no hook at all:

<!-- examples/placed.a -->
```
; 60 times a second. When the time is up it repeats the order until the search has ended.
interrupt:
        lda time
        beq +
        dec time
        bne ++
+       jsr caissa_move_now             ; does nothing if no search runs
++      jmp (old_irq)
```

**The routine does not look at the file.** If it is damaged, cut short or two bytes off, the routine writes anywhere and still says 0. So after a `LOAD` of its own see that there was no error, and that `CAISSA` is at `$20` from where the file begins. `caissa.rel` and `place.bin` have no load address; `CAISSA.REL` and `PLACE` on `caissa.d64` have one, `$2000` and `$C000`.

| A | Refused, and nothing has changed but the 16 bytes |
|---|---|
| 1 | BASE, WORK or TT does not begin a page |
| 2 | ZP is below `$02` or above `$A7`: there have to be 89 bytes |
| 3 | something would touch `$0000`-`$01FF`, `$D000`-`$DFFF` or `$FF00`-`$FFFF` |
| 4 | image, working memory and table overlap |

It takes up to 1.5 seconds. Interrupts may go on, but must leave the 16 bytes, the file and the image alone, and must not call the engine. Keep the routine and your program apart from the file and the new place. The file and the new place may overlap each other. The new place may lie under a ROM, for it is only written to. Load the file again before you place it another time.

### On your computer

<!-- archive python3 -->
```sh
python3 tools/place.py build/6502/caissa.rel engine.bin 0x1000 0x7000 0x8000 0x02
```

If the engine is a file of its own or has its final place in your program, this saves the routine. The numbers are BASE, WORK, TT and the first byte of the zero page. Use `engine.bin` instead of `core.bin`, and define `CAISSA_BASE` as your BASE before the include. If the addresses are not possible, it says why, and the exit code is that of the table above, or 5 for a file, number or path that is wrong.

### Where it may lie

What counts is what the processor sees **while a call runs**:

| Your program has switched in | `$01` | Image | WORK and TT |
|---|---|---|---|
| BASIC and KERNAL | `$37` | `$0200`-`$9FFF` | `$0200`-`$9FFF`, `$C000`-`$CFFF` |
| KERNAL | `$36` | `$0200`-`$CFFF` | `$0200`-`$CFFF` |
| neither | `$35` | `$0200`-`$CFFF` | `$0200`-`$CFFF`, `$E000`-`$FEFF` |

**`place.py` and `place.bin` do not know your ROMs, so the first two lines are for you to keep**, and so is a cartridge at `$8000`.

- BASE goes up to `$7000`, with the book to `$6800`. Low down mind what KERNAL and BASIC keep up to `$03FF`, and the screen at `$0400`.
- The image cannot lie under the KERNAL: it is one piece of 24 KB, and there are 8. WORK and TT can, both together only with a table of 2 KB or none: `$E000` and `$F000`, for example.
- Nothing lies in `$D000`-`$DFFF`, where an interrupt needs the chips, nor in the page `$FF00`, where the vectors are.

### RAM under the KERNAL

Switch the ROMs out before a call, `$01` = `$35`, and in again after it. Without the KERNAL the processor takes its vectors from the RAM:

- **RESTORE** cannot be kept off. Write the address of an `RTI` of your own to `$FFFA`.
- **Interrupts**: `SEI` before the call and `CLI` after it is the simplest way. The KERNAL's clock stands still meanwhile, and only the tick or a limit ends a search. Or write the address of your own handler to `$FFFE`. It must not switch a ROM in over the engine and call `move_now` then.

The way with `SEI` was tried in VICE, the other was not.

### Another zero page

Nothing that runs during a call may use the 89 bytes:

| During a call | Free, in one piece | ZP |
|---|---|---|
| The KERNAL's interrupt goes on, BASIC waits | `$02`-`$8F` | `$02` to `$37` |
| Only your own interrupt | all that it leaves alone, from `$02` on | up to `$A7` |
| BASIC and KERNAL both work | nothing: BASIC has `$02`-`$8F`, the KERNAL the rest but for `$FB`-`$FE` | |

### With make

In the repository, with llvm-mos (`MOS=` is its `bin` directory):

<!-- repository -->
```sh
make image IMAGE=build/mine BASE=0x2800 TT=0xC000 BOOK=1
make image IMAGE=build/mine BASE=0x3800 WORK=0x2800 TT=0xC000 BOOK=1
```

Each makes `core.bin` and `core.sym` in `build/mine`. The second leaves `$0801` to `$27FF` to your program.

| Variable | Default | |
|---|---|---|
| `BASE` | `0x2000` | the image |
| `WORK` | BASE + `0x6000`, with the book BASE + `0x6800` | working memory |
| `TT` | WORK + `0x1000` | the table |
| `TT_KB` | 4 | 4, 2 or 0. At equal nodes a node takes 1.8% longer with 2 and 3.9% longer with 0; what it costs in strength was not measured. 12 is for a host like `examples/tournament`, with `EVAL=classic`, `ROMS=0` and `TT=0xC000`: that table is also under the I/O and to the end of the memory, and `src/table_12k.inc` says what the host has to see to |
| `ZP` | `0x02` | first of the 89 bytes of zero page |
| `BOOK` | 0 | 1 adds the opening book, 2,047 bytes |
| `ROMS` | 1 | 0 if your program has BASIC and KERNAL switched out during calls: then the linker refuses only what `place.py` does |
| `STORAGE_MOVES` | 448, with Classic 431 | leave it |

The linker refuses whatever overlaps or lies under ROM or I/O. With the defaults of WORK and TT all three lie one after the other below `$A000`, so only a low BASE fits:

| `BASE` up to | with the book | |
|---|---|---|
| `0x2000` | `0x1800` | nothing to give |
| `0x2800` | `0x2000` | with `TT_KB=2` |
| `0x3000` | `0x2800` | with `TT_KB=0`, or if you give TT, for example `TT=0xC000` |
| `0x4000` | `0x3800` | if you give WORK and TT; WORK alone is enough with `TT_KB=0` |

At `$C000` there is room for only one of WORK and a table of 4 KB. `make relocatable` takes `BOOK` and `TT_KB` for another `caissa.rel`.

### BOS64

BOS64 has neither BASIC nor KERNAL. The plan for it: engine with book `$1000` to `$77FE`, working memory `$7800`, table `$8800`. Its disk code has variables nearly everywhere from `$04` to `$FE`. By its documents of 2026-12-26 the longest piece that it leaves alone is 25 bytes, `$21`-`$39`, or 30, `$AB`-`$C8`, in a program that does not save files. So no ZP lets the disk code run during a search: it has to rest, and finds its bytes unchanged afterwards. ZP = `$78` (`$78`-`$D0`) is better there than `$02`: it leaves alone `$02`-`$3F`, `$70`-`$75` and `$FA`-`$FB`, where screen, keys and compiled programs have theirs, so an interrupt with those may go on. This section is read, not tried.

## Uneven time

A program can stop early when nothing changes and think longer when the score falls. In 2,000 games against the same engine with even time this rule won 24 Elo (+10 to +38), with slightly less time in all. The rule, as `tools/sim/core_sim.c` in the repository has it, asked in every interrupt while a search runs:

<!-- tools/sim/core_sim.c -->
```c
static bool says_stop(uint64_t time)
{
    uint8_t depth = cpu.mem[image_start + DEPTH_DONE];

    if (depth && depth != uneven.depth) {
        uint16_t best = get(image_start + BEST, 2);
        int16_t score = get(image_start + SCORE, 2);

        uneven.same = best == uneven.best ? uneven.same + 1 : 0;
        uneven.limit = uneven.usual;
        if (depth > 2 && (!uneven.same || score < uneven.score - SCORE_FELL)) uneven.limit = 2 * uneven.usual;
        else if (uneven.same >= 2 && time >= uneven.usual / 2) return true;
        uneven.best = best;
        uneven.score = score;
        uneven.depth = depth;
    }
    if (cpu.mem[image_start + TROUBLE]) uneven.limit = 2 * uneven.usual;
    return time >= uneven.limit;
}
```

`cpu.mem[...]` and `get` read [what the search reports](API.md#what-a-search-reports); `SCORE_FELL` is 30, `time` is the time since the search began and what it needs to end. `usual` is the time for a move, and `limit` begins as the same, all else as 0. A move takes up to twice the usual time; with `usual` at 0.897 of the even time both used about the same. This is C to be read: in an interrupt it has to be assembly.

## How long it takes

[API.md](API.md#longest-times) has the longest times of all calls. The numbers in these pages are without the screen. For 100 nodes from the usual position the simulator needs 323,918 cycles, and VICE exactly as many with screen and interrupts off. With the screen on and the KERNAL's interrupt running VICE needs 7.3% more as PAL and 8.2% more as NTSC. The time also depends on what is left in the table from a game before.
