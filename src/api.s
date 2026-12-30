; What a host sees: the jump table, who this is, the parameter block, and the calls behind them.
;
; A host fills in the parameter block (PARAMETERS, see layout.inc), does a JSR to an entry of the jump
; table and reads the answer there. For every call:
;  - A, X and Y hold anything on return; the flags are as they were, D may be set, and I is never touched;
;  - the core's zero page is the host's again on return. While the call runs it is the core's, for an
;    interrupt and for the callback too: they must leave it alone. zp_exchange has the other's bytes;
;  - it takes at most 48 bytes of stack, its return address included, and what the callback takes for itself;
;  - STATUS says how it went; while the call runs STATUS means nothing.
; Only stop may be called while another call runs, and the parameter block is to be left alone until then, but for
; reading what a search reports. A search that is not made (status 4 or 5) leaves the other answers as they were.
;
; A search reports: at the end of each iteration it writes BEST, SCORE, NODES_DONE and DEPTH_DONE, as they would be
; if it ended there. An interrupt may come in the middle, so DEPTH_DONE is 0 while the others are written, and is
; written last. 0 means that there is none yet, or that one is being written: then leave the others alone. If it is
; not 0, all four are of one iteration, the last that ended. A host that looks seldom may miss a short iteration.
; DEPTH_DONE is also 0 from the beginning of the search, before the first call of the callback, to the end of the first
; iteration. In the first 2,100 cycles after the JSR an interrupt may still find the depth of the search before: a
; host that goes by it writes 0 there first.
;
; TROUBLE is not 0 from the moment when all moves have failed low at the root, so that the score is falling, to the
; end of that iteration: it is cleared after BEST, SCORE and NODES_DONE are written and before DEPTH_DONE is. It is 0
; whenever no search runs.
;
; At the end of a search the answers are the final ones, written in the same way; they may have a better move than the
; last iteration, with the same depth. They stay until the next search is made: no other call changes them, take_back
; or a new position neither.
;
; With this a host can spend its time unevenly: stop early when nothing changes, and go on in trouble. The core has
; no rule for that; says_stop in tools/sim/core_sim.c is one, and what it was worth is in RESULTS.md.
;
; IN is the address of a text for set_fen, or of 70 bytes for set_board: 64 pieces from a8 to h8, then the ranks
; below down to h1, each 0 or 1 pawn, 2 knight, 3 bishop, 4 rook, 5 queen, 6 king, and 8 more for Black;
; the side to move, 0 for White, anything else for Black; castling, bit 0 White short, 1 White long, 2 and 3 the
; same for Black; the square an en passant capture goes to, or $FF; half-moves since a capture or pawn move;
; the number of the move, 2 bytes. A square is 16 * rank + file, both from 0. What set_fen corrects, set_board
; does too: rights without king and rook at home, an en passant square where no such capture is legal, move 0.
; Neither may lie in the core's zero page: it is read when that is the core's. Nor may the log.
;
; legal and state are the same call. It writes COUNT, and LIST, the address of so many moves of 2 bytes as MOVE has
; them; they are there until the next call. And it writes GAME_STATE, the first of these that is so:
;   2 checkmate, 3 stalemate, 6 nobody can mate, 5 fifty moves without a capture or pawn move, 4 the position is
;   there for the third time, 1 check, 0 none of them.
; From 4 on it is a draw, but the core plays on if it is asked to. 4 counts positions since the last one set up.
;
; The log: make writes every move it plays to LOG, 2 bytes as MOVE, if fewer than LOG_MAX are there. LOG_COUNT
; says how many are; init, set_fen and set_board begin with none. take_back sets up the position the game began with
; and plays all of them again but the last. If there is none it gives status 3 and changes nothing; so too once make
; has played a move for which there was no room, or no log (the high byte of LOG is 0): then no move can be taken
; back until the next position is set up, whatever LOG_MAX is by then. While there is no log, as when a host has loaded
; a game and not set LOG again, it is status 3 too; once LOG points at the moves they can be taken back.
;  - The log may lie anywhere in RAM that the processor sees while a call runs, but not in the core's memory nor
;    from $D000 on. The host may move it between calls, moves and all, and change LOG_MAX. It must not change
;    LOG_COUNT or the moves written so far: they are played again without a test whether they are legal.
;  - take_back leaves history and table empty, as after a new position. So the next search depends only on the
;    game, not on what was searched in the line taken back. It is safe because neither holds anything of the
;    game: they only save time, and an empty table is one in which nothing is found.
;  - A take-back takes longer the longer the game: 1,502,063 cycles at most measured after 300. The callback is
;    called once for each move of the log, the one taken back too. Its answer is ignored, A and the time: a
;    half-finished game would be no position. It does not set the stop flag either. If the host calls stop
;    meanwhile, that counts for the next search, as after any other call.
;
; To save a game between calls, a host saves WORK, 4,096 bytes, the 4 bytes from PARAMETERS+32 on, LOG_COUNT, STOPPED
; and VALID, and the 2 * LOG_COUNT bytes of the log; without VALID there is no position. The table it may save too, or
; else fill with 0 before it goes on: then the next moves may differ, for the core has forgotten what it searched.
;
; The book: if bit 0 of FLAGS is set, the image has a book (BOOK=1) and that has a legal move for the position,
; search answers with it: SCORE, NODES_DONE and DEPTH_DONE are 0. In all else it is a search:
;  - without a position or a limit it is refused with status 4 or 5, whatever the book has, so that a host's
;    mistake shows at the first move;
;  - the callback is called when it begins, and once more when the book has nothing;
;  - the stop flag is cleared, but a stop does not keep the book from answering.
; History and table stay as they were. The book looks at the position alone, not at the clock or repetitions. An
; answer took 19,524 cycles at most, those of the callback not counted.
;
; A search that is told to end returns at most 100,000 cycles after that, once it knows a legal move; what
; the callback and interrupts take comes on top. Until then it goes on, and for that there is no
; bound: a position can have many captures that turn out illegal. From the first instruction of a search it
; took 88,910 cycles at most in most positions tested, but 275,000 in a valid one made for this and
; 314,000 in one that no game reaches: see RESULTS.md. These are times without the book. If the host wants it, the
; look into it comes first and adds up to 20,000 cycles: in other positions the most was 91,735 without and
; 105,767 with it.
;
; The callback, if its address has a high byte, is called by JSR by search and take_back: when a search begins,
; and from the first instruction of either to its return at least every 50,000 cycles. It may change A, X, Y and
; all flags but I. D is clear when it is called. It returns
;   A = 0, or anything else to end the search (take_back goes on);
;   X, Y = the time in jiffies, low and high byte, wherever that began: wanted only if JIFFIES is set.
;
; No other call uses the callback, and the 50,000 cycles do not hold for them. The longest times measured, which
; nobody has proved to be the longest there are; interrupts come on top. Those of init, set_board and set_fen are
; the most measured before the last change of the image, plus the change measured:
;   legal, state   56,662   166 legal moves, in a position that no game is likely to reach; 23,321 in crowded
;                           ones made by chance
;   make           33,626
;   init           30,235
;   set_board      27,212
;   set_fen        31,006   but 310 for each 0 before a number on top: 90,212 for a text of 254 characters, and
;                           82,147 for one with a clock of 200 digits
;
; Patched operand, written by each search before it is used: the low byte of the address at look, in
; search.s.
;
; The file has three parts: what fills the page of the header, the calls that play and show the game, last but
; fen.s before the tables, and behind the tables the search and what else has room there.

        .include "layout.inc"

        .globl make_move, replay, state, search, exchange, log_next     ; for game.s
        .globl header_end, enter, leave, stop, poll, any_nodes, stop_cleared, LETTERS, SPARE

        .section .text.front,"ax"

; ---- the jump table, at BASE ----

header:
        jmp init
        jmp set_fen
        jmp set_board
        jmp make_move
        jmp replay                      ; take_back
        jmp state                       ; legal
        jmp state
        jmp search
        jmp stop

; Ends the search that runs, or the next one if none does. For an interrupt or the callback, at any moment:
; one instruction sets the flag. Changes C, N and Z.
;
; The flag is cleared by search when it returns, whatever its status, and by any call that is refused with
; status 4, which init, set_fen and set_board never are. go, hint and reset of game.s clear it, too, and
; nothing else does: a stop that comes when no search runs ends the next one of the bare core as soon as that
; knows a legal move, also in a new game. So a host that stops by a timer's interrupt has to disarm the timer
; when search has returned, and then may write 0 to PARAMETERS+34, to drop a stop that came too late.
stop:
        sec
        ror STOPPED
        rts

        .if . - header != 0x20
        .error "the name must be at BASE+$20"
        .endif
name:   .ascii "CAISSA"
        .byte 2                         ; version of this interface: 2 has game.s
        .word WORK, TT
        .byte 4*TT_KB, ZP
        .word load_end-BASE             ; length of the image, book included

; Room before the parameter block for two tables of fen.s, by type of piece.
SPARE:                                  ; those a side has at first, at 0 its pawns
        .byte 8, 0, 2, 2, 2, 1, 1, 0
LETTERS:
        .ascii "PNBRQK"
        .word board                     ; where the pieces are: the one on a square is at board + square

        .fill PARAMETERS-BASE-(. - header)
        .fill 64                        ; the parameter block
header_end:

; ---- to and from the core ----

; A call begins with PHP, before any flag changes, and a JSR to one of these; it ends at leave. enter_game
; goes there itself if there is no position. It clears the stop flag, for the call may be a search.
enter_game:
        jsr enter
        lda VALID
        bne left
        sta STOPPED
        pla
        pla
        lda #NO_POSITION
leave:                                  ; A = the status
        sta STATUS
        jsr exchange
        plp
left:   rts

enter:  cld
; The core's zero page for the host's, or back. Out: X = $FF. Changes A, Y, N, Z.
exchange:
        ldx #zp_end-ZP-1
1:      lda ZP,x
        ldy zp_exchange,x
        sta zp_exchange,x
        sty ZP,x
        dex
        bpl 1b
        rts

; ---- the host's say during a search ----

; Has the search to end? Asks the callback, if there is one, and looks at the time.
; Out: Z clear = yes; X = ply. Changes A, Y, C, V.
poll:
        lda CALLBACK+1
        beq 1f
        jsr ask
        lda JIFFIES
        ora JIFFIES+1
        beq 1f
        txa
        sec
        sbc started
        tax
        tya
        sbc started+1
        cpx JIFFIES
        sbc JIFFIES+1
        bcc 1f
        jsr stop
1:      ldx ply
        lda STOPPED
        rts

; Out: X, Y = the time. Changes A and the flags.
ask:    jsr call_host
        cld
        cmp #1
        bcc 2f
        sta STOPPED
2:      rts
call_host:
        jmp (CALLBACK)

; ---- the calls ----

        .text

; Plays MOVE in the game, if it is legal, and writes it to the log.
make_move:
        php
        jsr enter_game
        jsr eval_reset                  ; or log_top would send events anywhere: see eval.s. Classic: its sums are those of ply 0
        lda MOVE
        sta mv_from
        lda MOVE+1
        sta mv_code
        jsr move_pseudo_legal
        bcc 3f
        jsr in_check
        sta checker
        jsr move_legal
        bcc 3f
        lda LOG_COUNT
        cmp LOG_MAX
        lda LOG_COUNT+1
        sbc LOG_MAX+1
        lda LOG+1
        beq 1f
        bcc 2f
1:      sec                             ; no room, or no log: one that misses a move is of no use any more
        ror VALID
        bmi 4f                          ; always
2:      jsr log_next
        jsr put_move
4:      jsr commit
done:
        lda #DONE
        .byte 0x2C                      ; BIT, to skip the next
3:      lda #BAD_MOVE
        .byte 0x2C
no_take_back:
        lda #NO_TAKE_BACK
        jmp leave

; take_back: sets up the position that the game began with and plays the moves of the log again, but the last.
; One eval_reset does for all of them: a commit after another leaves log_top where an update may write,
; and Classic evaluates nothing before the next.
        .set to_play, nodes             ; 2 bytes: 0 less the moves left, and one
replay:
        php
        jsr enter_game
        lda VALID
        lsr                             ; 0 and the carry if the log has every move
        bne no_take_back
        lda LOG+1
        beq no_take_back                ; no log now
        lda #0
        sbc LOG_COUNT
        sta to_play
        lda #0
        sbc LOG_COUNT+1
        sta to_play+1
        bcs no_take_back                ; no move
        jsr load_start
        jsr tell_host                   ; here, for load_start and eval_reset take long
        jsr eval_reset
2:      inc to_play
        bne 3f
        inc to_play+1
        beq done
3:      jsr log_next
        ldy #0
        lda (end),y
        sta mv_from
        iny
        lda (end),y
        sta mv_code
        and #0x77
        sta mv_to
        jsr commit
        jsr tell_host
        jmp 2b

; Calls the callback, if there is one. What it says does not matter: take_back has to come to its end.
; Changes A, X, Y and flags as the callback likes, but D is clear.
tell_host:
        lda CALLBACK+1
        beq 1f
        jsr call_host
        cld
1:      rts

; legal and state are one: the legal moves, in the order in which they are made, and how the game stands.
; The moves are written from moves_end down, the last first. They do not reach those not yet looked at, for there
; are fewer than 225: see MAX_MOVES in moves.h of the model.
        .set untried, losing
state:
        php
        jsr enter_game
        jsr in_check
        sta checker
        ldx #0                          ; storage_from begins a page
        stx end
        stx COUNT
        lda #>storage_from
        sta end+1
        jsr gen_captures
        jsr gen_quiets
        lda end                         ; under 256 moves
        sta untried
        lda #<moves_end
        sta end
        lda #>moves_end
        sta end+1
1:      ldx untried
        beq 3f
        dec untried
        lda storage_to-1,x
        sta mv_code
        and #0x77
        sta mv_to
        lda storage_from-1,x
        sta mv_from
        jsr move_legal
        bcc 1b
        inc COUNT
        lda end
        sbc #2
        sta end
        bcs 2f
        dec end+1
2:      jsr put_move
        bne 1b                          ; always
3:      lda end
        sta LIST
        lda end+1
        sta LIST+1

; X = the answer. What comes first here wins.
        ldx #STALEMATE
        lda COUNT
        bne 1f
        lda checker
        bmi state_known
        dex                             ; CHECKMATE
        bne state_known                 ; always
1:      ldx #0                          ; as in evaluate_bare, but for both sides together
        stx pieces
2:      jsr count_pieces
        bcs 4f
        lda pieces
        cmp #2
        bcc 3f                          ; one knight or nothing
        and #0x0F
        bne 4f                          ; not only bishops
3:      cpx #BLACK_LIST
        ldx #BLACK_LIST
        bcc 2b
        ldx #INSUFFICIENT
        bne state_known                 ; always
4:      ldx #FIFTY_MOVES
        lda halfmoves
        cmp #100
        bcs state_known
        ldx ply
        lda reversibles
        jsr is_repetition
        bcc 5f
        jsr repeats_again
5:      ldx #REPEATED
        bcs state_known
        ldx #CHECKED
        lda checker
        bpl state_known
        dex                             ; IN_PLAY
state_known:
        stx GAME_STATE
        jmp done

        .section .host,"ax"

; Out: end = where the next move of the log is, which counts from now on. Changes A, C, V.
log_next:
        lda LOG_COUNT+1
        sta end+1
        lda LOG_COUNT
        asl
        rol end+1                       ; clears the carry: under 32,768 moves
        adc LOG
        sta end
        lda end+1
        adc LOG+1
        sta end+1
        inc LOG_COUNT
        bne 1f
        inc LOG_COUNT+1
1:      rts

; Writes the move in hand to end as a host has it. Out: Z clear. Changes A, Y.
put_move:
        ldy #0
        lda mv_from
        sta (end),y
        lda mv_code
        iny
        sta (end),y
        rts

; Searches the position. The stop flag is cleared as late as can be: what sets it before then
; meant this search, and must not end the next one.
search:
        php
        jsr enter_game
        lda CALLBACK+1
        bne 1f
        jsr any_nodes
        ora DEPTH
        beq 2f
        lda JIFFIES
        ora JIFFIES+1
        beq 1f
2:      lda #NO_LIMIT
        bne search_ends                 ; always
1:      lda #0                          ; it is made: no iteration has ended yet. TROUBLE is 0
        sta DEPTH_DONE
        ldx #<STOPPED
        lda CALLBACK+1
        beq 3f
        jsr ask
        stx started
        sty started+1
        ldx #<name                      ; a byte that is not 0: look goes to poll every time
3:      stx look+1
        .if BOOK
        jsr book_or_search
        .else
        jsr search_run
        .endif
        lda #DONE
search_ends:
        sta STATUS
        jsr exchange
        inx                             ; 0
        stx STOPPED
stop_cleared:
        plp
        rts

        .section .text.front,"ax"       ; what fills the page of the header
; Out: A = 0, and Z set, if NODES is 0. Changes nothing else.
any_nodes:
        lda NODES
        ora NODES+1
        ora NODES+2
        ora NODES+3
        rts
