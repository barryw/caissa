; What a user interface plugs into: commands to play a game, and one hook by which it hears of all that happens.
;
; It is a layer on the calls of api.s, about chess and nothing else: position, rules, moves, search, result. It knows no
; keys, screen, clock or network, nor who plays a side. The engine below knows nothing of it.
;
; A command is a JSR to an entry of the table below. What it reads and answers is in the parameter block: see
; layout.inc. It returns with its status in A and the flags N and Z of that; X, Y, C and V hold anything, D is clear, I is
; never touched. If HOOK has a high byte, the commands call that address by JSR with the number of an event in A:
;
;   new_game, from_fen, from_board  POSITION_SET, then TURN or GAMEOVER
;   play                            MOVED, then TURN or GAMEOVER
;   back                            UNMOVED, then TURN; TICK before
;   go                              THINKING, BESTMOVE, MOVED, then TURN or GAMEOVER; TICK and INFO after THINKING.
;                                   Cancelled, it ends with BESTMOVE
;   hint                            THINKING, HINT, with TICK and INFO between them
;   ponder                          TICK alone; after the right reply INFO too, then MOVED, TURN, BESTMOVE, MOVED, and
;                                   TURN or GAMEOVER. If nothing comes of it, no more
;   resign, draw, flag              GAMEOVER
;   any of them, if refused         REFUSED alone, with STATUS. The game is as before, but a bad position leaves none
;
; - The hook may change A, X, Y and all flags but I. In every event but TICK the zero page is the host's. In TICK, as for
;   an interrupt, it is the core's.
; - TICK comes as the callback of api.s does, at least every 50,000 cycles, and the hook answers in the same way: A = 0 to
;   go on, X and Y the time, if JIFFIES is set. TICK is 0, so a hook that does nothing but RTS goes on.
; - INFO comes between two moves of the root, when the best move or the depth is another than was said last. No event
;   comes of a move that the search only tries.
; - With NO_TICK in FLAGS neither TICK nor INFO comes. CALLBACK is left alone then, and a search is that of api.s to the
;   cycle: without a CALLBACK it costs nothing to have a hook, and needs NODES or DEPTH, and no JIFFIES. What it reports
;   can be read as api.s says, and DEPTH_DONE is 0 from THINKING on until there is something.
; - While a command runs only move_now, cancel, reply, write_text and read_text may be called; any other answers BUSY and
;   does nothing. The hook may call all five, an interrupt the first three.
; - move_now and cancel are for a search of go, hint or ponder. When none runs they answer NOT_THINKING, and nothing is
;   kept for the next one.
; - Without a hook a search has the host's CALLBACK, and all else is the same but that nobody hears of it.
;
; ponder is for the time of the other side, which is to move. The core takes the reply that its table expects, plays it for
; itself, and thinks about its own move after that. When the other's move comes, the hook in a TICK, or an interrupt,
; writes FROM, TO and PROMOTION and calls reply, at any moment. That answers in A:
;   DONE          it is the one expected. The search goes on, and JIFFIES count from here. In the end ponder plays both
;                 moves, as play and go would, and answers DONE.
;   NO_ANSWER     it is not. The search ends, and ponder answers NO_ANSWER: the game is as before, and the host goes on
;                 with play and go. The table still has what was found.
;   NOT_THINKING  no ponder waits for a move: it has not begun to, it has ended, or it has one. The host keeps the move
;                 until ponder has returned, and writes it again.
; ponder answers NO_ANSWER, too, if there is no legal move to expect or the game would be over after it, and if the search
; comes to its end, by itself or by an order, before the move does. cancel after the right reply gives up both moves.
; NODES count from the beginning, and so do JIFFIES if the hook hears no TICK.
; The guess is taken back before anything is played. So nothing of the game is ever made by a guess: no event, no move in
; the log. Only the board shows it while the search runs.
;
; reset is for a host that has broken off a command, so that it never returned: see there. It answers DONE.
;
; These four, reply and reset send no event, whatever they answer, and nor do BUSY and NO_ANSWER. targets sends one only if
; it is refused.
; src/include/caissa_core.h has all numbers for a host.

        .include "layout.inc"

        .set idle, zp_exchange-ZP       ; + a name of the core's zero page: that byte while the host has its own

; In the core's zero page, for the list of moves.
        .set left, scratch              ; how many are still to be looked at
        .set its_from, scratch+1
        .set its_to, scratch+2

; The version of the engine, from the file VERSION, for a host to read. That of the interface is in the header, in api.s.
        .section .version,"a"
version:
        .byte VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH

        .section .game,"ax"
        .globl game, game_memory, game_memory_end, tick, only_tick, ahead

game:   jmp new_game
        jmp from_fen
        jmp from_board
        jmp play
        jmp back
        jmp go
        jmp hint
        jmp move_now
        jmp cancel
        jmp resign
        jmp draw
        jmp flag
        jmp targets
        jmp write_text
        jmp read_text
        jmp reset
        jmp ponder
        jmp reply

; ---- what the search asks, in place of the host's callback ----

; In the core's zero page. At ply 0 the board is that of the game.
tick:
        lda ply
        bne only_tick
        lda best_from
        cmp told
        bne inform
        lda best_to
        cmp told+1
        bne inform
        lda reached
        cmp told+2
        bne inform
only_tick:
        lda #TICK
        ldx HOOK+1                      ; the host may have taken it away
        beq 1f
        jmp (HOOK)
1:      rts

; The same for ponder. Until the move has come nobody is told what the core thinks, and its time has not begun.
ahead:  lda hit
        bne tick
        jsr only_tick
        stx started
        sty started+1
        rts

inform: lda best_from
        ora best_to
        beq only_tick                   ; it knows no move yet
        lda best_from
        sta told
        lda best_to
        sta told+1
        lda reached
        sta told+2
        lda TROUBLE                     ; which a report clears, and this is none of the end of an iteration
        pha
        jsr report
        pla
        sta TROUBLE
        jsr exchange
        jsr unpack_best
        lda #INFO
        jsr send
        jsr exchange
        jmp only_tick

; Does the hook hear TICK? Out: Z clear = yes. Changes A.
ticks:  lda HOOK+1
        beq 1f
        lda FLAGS
        and #NO_TICK
        eor #NO_TICK
1:      rts

; Puts tick, ahead or only_tick, X = its low byte, in CALLBACK, if the hook hears it. Changes A.
hook_in:
        lda CALLBACK
        sta callback_kept
        lda CALLBACK+1
        sta callback_kept+1
        jsr ticks
        beq 1f
        lda #>tick                      ; link.ld checks that all are in this page
        sta CALLBACK+1                  ; first: reset goes by it
        stx CALLBACK
1:      rts

hook_out:
        lda callback_kept
        sta CALLBACK
        lda callback_kept+1
        sta CALLBACK+1
        rts

; ---- to end a search, from the hook or an interrupt ----

; They change A and flags only.
cancel:
        sec
        bcs 1f                          ; always
move_now:
        clc
1:      cld
        lda thinking
        beq 3f
        bcc 2f
        sta cancelled
2:      sta asked                       ; not 0
        sta STOPPED
        lda #DONE
        rts
3:      lda #NOT_THINKING
        rts

; The other's move has come: FROM, TO, PROMOTION. For ponder, at any moment. Changes A and flags only.
reply:  cld
        lda thinking
        beq 3b
        lda goal
        ora hit
        bne 3b
        lda STOPPED
        bne 1f                          ; it ends already
        lda FROM
        cmp guess
        bne 1f
        lda TO
        cmp guess+1
        bne 1f
        lda guess+2
        beq 2f                          ; no promotion: then play does not look at it either
        cmp PROMOTION
        bne 1f
2:      inc hit
        lda #DONE
        rts
1:      lda #NO_ANSWER
        sta STOPPED
        rts

; ---- after a program that was broken off ----

; For a host that knows that no call runs any more, although one may not have returned: any command can be given then. If
; the core was at work, or in an event of a search, the position is lost, and VALID says so. In any other event it is
; whole. The core cannot tell that a call of api.s was broken off: then the host sets up a position. The bytes that the
; host had in the zero page are not given back.
reset:
        lda busy
        and #1                          ; 2 in an event
        ora thinking
        beq 1f
        lda #0
        sta VALID
1:      lda CALLBACK+1
        cmp #>tick                      ; a host has none in this page
        bne 2f
        jsr hook_out
2:      jsr put_last_ranks              ; or captures would be slower until the next search for one en passant
        lda #0
        sta thinking                    ; before STOPPED, as at the end of a search
        sta STOPPED
        sta TROUBLE
        cld
        jmp done

; ---- a position ----

new_game:
        ldx #0
        jsr begin
        jsr init
        jmp set_up
from_fen:
        ldx #0
        jsr begin
        jsr set_fen
        jmp set_up
from_board:
        ldx #0
        jsr begin
        jsr set_board
set_up: lda STATUS
        beq 1f
        jmp refuse
1:      sta RESULT
        sta NUMBER
        sta NUMBER+1
        ldx #POSITION_SET

; There is another position: says so with the event X, and then whose turn it is or how the game has ended. RESULT is 0,
; and right before the first of the two. SIDE is said again: the hook may have written it for a command that was BUSY.
changed:
        txa
        pha
        lda idle+side
        sta SIDE
        .irp k, 0,1,2,3
        lda now_hash+PAST*\k
        sta CHECK+\k
        .endr
        jsr state
        lda GAME_STATE
        cmp #CHECKMATE
        bcc 1f
        jsr set_result
1:      pla
        cmp #MOVED
        bne 2f
        jsr mark_check
        lda #MOVED
2:      jsr send
        lda idle+side
        sta SIDE
        lda RESULT
        bne over
        lda #TURN
        bne last_event                  ; always

; ---- the end of a game ----

; SIDE is who loses: the side to move, if the host has not written the other one there.
resign: ldy #RESIGNED
        bne 1f                          ; always
draw:   ldy #AGREED
        bne 1f                          ; always
flag:   ldy #FLAG_FELL
1:      ldx #2
        jsr begin
        sty GAME_STATE
        tya
        jsr set_result
over:   lda #GAMEOVER
        bne last_event                  ; always

; In: A = GAME_STATE, 2 or more; SIDE. Out: RESULT. Changes A, X.
set_result:
        ldx #DRAWN
        cmp #CHECKMATE
        beq 1f
        cmp #RESIGNED
        beq 1f
        cmp #FLAG_FELL
        bne 2f
1:      ldx #WHITE_WON
        lda SIDE
        bne 2f
        inx                             ; BLACK_WON
2:      stx RESULT
        rts

; ---- the beginning and the end of a command ----

; Ends the command that calls it, if it cannot be. In: X = 0, or 1 if there has to be a position, or 2 if the game has to
; go on, too. Keeps Y. Changes A, X.
begin:
        cld
        lda busy
        bne 3f
        inc busy
        dex
        bmi 1f
        lda VALID
        beq 2f
        dex
        bmi 1f
        lda RESULT
        bne 4f
1:      rts
3:      pla                             ; the block belongs to the command that runs
        pla
        lda #BUSY
        rts
2:      ldx #NO_POSITION
        .byte 0x2C                      ; BIT, to skip the next
4:      ldx #GAME_IS_OVER
        pla
        pla
        txa
refuse:                                 ; A = the status
        sta STATUS
        lda #REFUSED
        jsr send
        lda #0
        sta busy
        lda STATUS
        rts

last_event:                             ; A = the event
        jsr send
done:   lda #DONE
        sta STATUS
        sta busy
        rts

; Tells the host. In: A = the event; the zero page is the host's. Changes all registers and flags but D and I.
send:   ldx HOOK+1
        beq 1f
        inc busy                        ; 2: see reset
        jsr 2f
        dec busy
        cld
1:      rts
2:      jmp (HOOK)

; ---- a move of the host ----

play:
        ldx #2
        jsr begin
play_on:
        lda TO
        and #0x88                       ; where a move of api.s has the promotion
        bne bad_move
        lda FROM
        sta MOVE
        jsr promotes
        bne 3f
        ldx PROMOTION
        beq 1f
        cpx #QUEEN+1
        bcs bad_move
        dex
        beq bad_move                    ; a pawn
        lda PROMOTIONS-1,x
        ora TO
        jmp 4f
1:      jsr list_targets                ; the piece is missing, but is there such a move?
2:      dex
        bmi bad_move
        lda storage_from,x
        cmp TO
        bne 2b
        lda #WHICH_PIECE
        bne to_refuse                   ; always
bad_move:
        lda #BAD_MOVE
to_refuse:
        jmp refuse
3:      lda #0
        sta PROMOTION
        lda TO
4:      sta MOVE+1

; Plays MOVE, which FROM, TO and PROMOTION have too.
play_it:
        jsr describe
        jsr write_san
        jsr make_move
        lda STATUS
        bne to_refuse
        inc NUMBER
        bne 1f
        inc NUMBER+1
1:      ldx #MOVED
        jmp changed

; ---- a move taken back ----

back:
        ldx #1
        jsr begin
        ldx #<only_tick
        jsr hook_in
        jsr replay
        jsr hook_out
        lda STATUS
        bne to_refuse
        sta RESULT
        jsr enter                       ; the move is still in the log, behind the others
        jsr log_next
        ldy #1
        lda (end),y
        pha
        dey
        lda (end),y
        pha
        jsr exchange
        lda LOG_COUNT                   ; log_next has counted it
        bne 1f
        dec LOG_COUNT+1
1:      dec LOG_COUNT
        pla
        tax
        pla
        tay
        txa
        jsr unpack
        jsr describe
        lda NUMBER
        bne 1f
        dec NUMBER+1
1:      dec NUMBER
        ldx #UNMOVED
        jmp changed

; ---- a move of the core ----

no_limit:
        lda #NO_LIMIT
        jmp refuse

in_vain:
        lda #0
        sta busy
        lda #NO_ANSWER
        sta STATUS
        rts

ponder: ldy #0
        beq 1f                          ; always
go:     ldy #BESTMOVE
        bne 1f                          ; always
hint:   ldy #HINT
1:      ldx #2
        jsr begin
        jsr ticks
        bne 1f
        lda CALLBACK+1
        bne 1f
        jsr any_nodes                   ; as search has it, but before THINKING is said
        ora DEPTH
        beq no_limit
        lda JIFFIES
        ora JIFFIES+1
        bne no_limit
1:      sty goal
        lda #0
        sta DEPTH_DONE                  ; that of the search before
        ldx #2
2:      sta told,x
        dex
        bpl 2b
        sta idle+best_from              ; for the first tick, before the search has begun
        sta idle+best_to
        sta idle+reached
        sta asked
        sta cancelled
        sta STOPPED
        sta hit
        tya
        bne 1f
        jsr play_guess
        bcs in_vain
        inc thinking
        ldx #<ahead
        bne 2f                          ; always
1:      inc thinking                    ; from here on move_now and cancel count
        lda #THINKING
        jsr send
        ldx #<tick
2:      jsr hook_in
        jsr search
        jsr hook_out
        lda #0
        sta thinking                    ; in this order: nothing sets STOPPED any more
        sta STOPPED
        lda STATUS
        beq 3f
        jmp refuse
3:      lda goal
        beq pondered
say_best:
        jsr find_why
        jsr unpack_best
        lda goal
        jsr send
        lda cancelled
        bne to_done
        lda goal
        cmp #HINT
        beq to_done
        jsr unpack_best                 ; again: the hook may have written another move there, as read_text does
        lda BEST
        sta MOVE
        lda BEST+1
        sta MOVE+1
        jmp play_it
to_done:
        jmp done

pondered:
        jsr take_guess_back
        lda hit
        beq 1f
        lda cancelled
        beq 2f
1:      jmp in_vain
2:      ldx #2
3:      lda guess,x
        sta FROM,x
        dex
        bpl 3b
        jsr play_on                     ; which ends as a command does; the search has ended, so nothing can come between
        inc busy
        lda #BESTMOVE
        sta goal
        bne say_best                    ; always

; Plays the reply that the table expects, for the search alone. Out: carry set = there is none, or the game is over after
; it, and nothing has changed. Changes all registers.
play_guess:
        jsr enter
        jsr eval_reset                  ; as make_move has it
        jsr table_find
        bcc 1f
        jsr table_read
        jsr move_pseudo_legal           ; it may be of another position with the same hash, or no move
        bcc 1f
        jsr in_check
        sta checker
        jsr move_legal
        bcs 2f
1:      jsr exchange
        sec
        rts
2:      ldx mv_from                     ; not by way of FROM, where the host may write at any moment
        stx guess
        ldy mv_code
        jsr unpack_to
        sta guess+1
        stx guess+2
        lda castle
        sta before_castle
        lda ep
        sta before_ep
        lda halfmoves
        sta before_halfmoves
        lda reversibles
        sta before_reversibles
        ldx #1
4:      lda fullmove,x
        sta before_fullmove,x
        lda GAME_STATE,x                ; and COUNT
        sta before_state,x
        dex
        bpl 4b
        jsr commit
        lda undo_cap_slot
        sta before_slot
        jsr exchange
        jsr state
        lda GAME_STATE
        cmp #CHECKMATE
        bcc 5f
        jsr take_guess_back
        sec
5:      rts

; What commit does not keep is in before_; the hash of the position is CHECK. commit has moved as many of the earlier ones
; as now count, and the place that it wrote over first was that of one too old: a game that goes on has under 100.
take_guess_back:
        jsr enter
        lda guess
        sta undo_from
        lda guess+1
        sta undo_to
        lda before_slot
        sta undo_cap_slot
        lda before_castle
        sta castle
        lda before_ep
        sta ep
        lda side
        eor #BLACK
        sta side
        ldx #0
        jsr unmake_board
        ldx #GAME_PLIES
        ldy reversibles
        beq 2f
1:      .irp k, 0,1,2,3
        lda past_hash+PAST*\k-1,x
        sta past_hash+PAST*\k,x
        .endr
        dex
        dey
        bne 1b
2:      .irp k, 0,1,2,3
        lda CHECK+\k
        sta now_hash+PAST*\k
        .endr
        lda before_halfmoves
        sta halfmoves
        lda before_reversibles
        sta reversibles
        ldx #1
3:      lda before_fullmove,x
        sta fullmove,x
        lda before_state,x
        sta GAME_STATE,x
        dex
        bpl 3b
        jmp exchange

; Out: WHY. The first of these that is so.
find_why:
        ldx #CANCELLED
        lda cancelled
        bne 9f
        ldx #FROM_BOOK
        lda NODES_DONE
        ora NODES_DONE+1
        ora NODES_DONE+2
        ora NODES_DONE+3
        beq 9f
        ldx #MOVE_NOW
        lda asked
        bne 9f
        ldx #DEPTH_REACHED
        lda DEPTH_DONE
        beq 1f
        cmp DEPTH
        beq 9f
        cmp #32
        beq 9f
1:      ldx #TIME_UP
        ldy #3
2:      lda NODES,y
        cmp NODES_DONE,y
        bne 9f
        dey
        bpl 2b
        ldx #NODES_SEARCHED
9:      stx WHY
        rts

; ---- what a move is ----

; Where the bits of a promotion are in a move of api.s, by piece from KNIGHT on.
PROMOTIONS:
        .byte 0x88, 0x80, 0x08, 0

; Is the move from FROM to TO one of a pawn to its last rank? Out: Z set = yes. Changes A, X.
promotes:
        ldx FROM
        lda board,x
        and #7
        cmp #PAWN
        bne 1f
        lda TO
        and #0x70
        beq 1f
        eor #0x70
1:      rts

; Writes FROM, TO and PROMOTION from a move of api.s in the position. In: A, Y = its bytes. Changes A, X.
unpack_best:
        lda BEST
        ldy BEST+1
unpack: sta FROM
        tax
        jsr unpack_to
        sta TO
        stx PROMOTION
        rts

; In: X = the square that a move leaves, Y = its second byte. Out: A, X = as TO and PROMOTION. Keeps Y.
unpack_to:
        lda board,x
        and #7
        cmp #PAWN
        bne 2f
        tya
        and #0x70
        beq 1f
        eor #0x70
        bne 2f
1:      tya
        and #0x88
        ldx #4
1:      dex
        cmp PROMOTIONS,x
        bne 1b
        inx
        inx
        bne 3f                          ; always
2:      ldx #0
3:      tya
        and #0x77
        rts

; Writes PIECE, TAKEN, TAKEN_AT, ROOK_FROM and ROOK_TO for the move from FROM to TO in the position. Changes A, X, Y.
describe:
        lda #NONE
        sta TAKEN_AT
        sta ROOK_FROM
        sta ROOK_TO
        ldx FROM
        lda board,x
        sta PIECE
        ldy TO
        lda board,y
        sta TAKEN
        beq 1f
        sty TAKEN_AT
        rts
1:      lda PIECE
        and #7
        cmp #PAWN
        beq 3f
        cmp #KING
        bne 4f
        tya                             ; by two files?
        sec
        sbc FROM
        cmp #2
        beq 2f
        cmp #0xFE
        bne 4f
        iny
        sty ROOK_TO
        dey
        dey
        dey
        sty ROOK_FROM
        rts
2:      iny
        sty ROOK_FROM
        dey
        dey
        sty ROOK_TO
        rts
3:      tya
        eor FROM
        and #7
        beq 4f
        tya                             ; en passant
        eor #0x10
        sta TAKEN_AT
        lda PIECE
        eor #BLACK
        sta TAKEN
4:      rts

; ---- the list of legal moves ----

; Begins with the list of state, in the core's zero page. Changes A, X, Y.
first_move:
        jsr enter
        lda LIST
        sta end
        lda LIST+1
        sta end+1
        lda COUNT
        sta left
        rts

; Out: carry set = there is none any more; else its_from, and its_to, in A too. Keeps X. Changes Y.
next_move:
        lda left
        beq 2f
        dec left
        ldy #0
        lda (end),y
        sta its_from
        iny
        lda (end),y
        and #0x77
        sta its_to
        lda end
        clc
        adc #2
        sta end
        bcc 1f
        inc end+1
1:      lda its_to
        clc
        rts
2:      sec
        rts

; Where the piece on FROM can go: COUNT, and LIST, the address of so many squares.
targets:
        ldx #2
        jsr begin
        jsr list_targets
        stx COUNT
        lda #<storage_from
        sta LIST
        lda #>storage_from
        sta LIST+1
        jmp done

; Out: X = how many, storage_from = the squares. The four moves of a promotion follow each other in the list.
list_targets:
        jsr state
        jsr first_move
        ldx #0                          ; storage_from-1 is at the edge of the board, and no square
1:      jsr next_move
        bcs 2f
        ldy its_from
        cpy FROM
        bne 1b
        cmp storage_from-1,x
        beq 1b
        sta storage_from,x
        inx
        bne 1b                          ; always
2:      txa
        pha
        jsr exchange
        pla
        tax
        rts

; ---- texts ----

; The move in FROM, TO and PROMOTION, as e7e8q.
write_text:
        cld
        ldx #0
        lda FROM
        jsr put_square
        lda TO
        jsr put_square
        ldy PROMOTION
        beq end_text
        lda LETTERS-1,y
        ora #0x20                       ; a small one
        jsr put
end_text:
        lda #0                          ; DONE
        sta TEXT,x
        rts

; The other way. Capitals will do, and the letters of the C64's keyboard.
read_text:
        cld
        ldx #0
        jsr get_square
        bcs no_text
        sta FROM
        jsr get_square
        bcs no_text
        sta TO
        lda TEXT,x
        tay
        beq 2f
        and #0x5F
        ldy #QUEEN
1:      cmp LETTERS-1,y
        beq 3f
        dey
        cpy #KNIGHT
        bcs 1b
no_text:
        lda #BAD_MOVE
        rts
3:      lda TEXT+1,x                    ; and that is all
        bne no_text
2:      sty PROMOTION
        lda #DONE
        rts

; In: X = place in TEXT. Out: A = the square, X = the place after it; or carry set = there is none. Changes Y.
get_square:
        lda TEXT,x
        inx
        and #0x5F
        sec
        sbc #'A'
        cmp #8
        bcs 1f
        sta san_square
        lda TEXT,x
        inx
        sec
        sbc #'1'
        cmp #8
        bcs 1f
        asl
        asl
        asl
        asl
        ora san_square                  ; the carry is clear
1:      rts

; X = place in TEXT, which goes on. Change A.
put_square:                             ; A = the square
        pha
        jsr put_file
        pla
put_rank:
        lsr
        lsr
        lsr
        lsr
        clc
        adc #'1'
        bne put                         ; always
put_file:
        and #7
        clc
        adc #'a'
put:    sta TEXT,x
        inx
        rts

; The move that is about to be played, in standard notation but for the check: PIECE, TAKEN and the others are there.
write_san:
        jsr state
        lda #0
        sta rivals
        jsr first_move
1:      jsr next_move                   ; which others like it can go there?
        bcs 4f
        cmp TO
        bne 1b
        ldx its_from
        cpx FROM
        beq 1b
        lda board,x
        cmp PIECE
        bne 1b
        ldy #0x80                       ; bit 0: on the same file; bit 1: on the same rank
        txa
        eor FROM
        tax
        and #7
        bne 2f
        iny
2:      txa
        and #0x70
        bne 3f
        iny
        iny
3:      tya
        ora rivals
        sta rivals
        bne 1b                          ; always
4:      jsr exchange
        ldx #0
        lda ROOK_FROM
        bmi 2f                          ; NONE
        ldy #5
        and #7
        beq 1f
        ldy #3
1:      lda CASTLES,x
        jsr put
        dey
        bne 1b
        jmp end_text
2:      lda PIECE
        and #7
        tay
        dey
        bne 3f
        lda TAKEN
        beq 7f
        bne 5f                          ; always: a pawn that captures has its file
3:      lda LETTERS,y
        jsr put
        lda rivals
        beq 6f
        lsr
        bcc 5f                          ; none on its file
        lsr
        bcc 4f                          ; none on its rank
        lda FROM
        jsr put_file
4:      lda FROM
        jsr put_rank
        bne 6f                          ; always
5:      lda FROM
        jsr put_file
6:      lda TAKEN
        beq 7f
        lda #'x'
        jsr put
7:      lda TO
        jsr put_square
        ldy PROMOTION
        beq 8f
        lda #'='
        jsr put
        lda LETTERS-1,y
        jsr put
8:      jmp end_text

; The end of it, when the move is played and state has seen the position. Changes A, X, Y.
mark_check:
        ldy idle+checker
        bmi 3f                          ; NONE
        ldx #0
1:      inx
        lda TEXT,x
        bne 1b
        lda #'+'
        ldy COUNT
        bne 2f
        lda #'#'
2:      jsr put
        jmp end_text
3:      rts

CASTLES:
        .ascii "O-O-O"

; ---- its own memory, all 0 when no command runs, or worth nothing then ----

game_memory:
busy:           .byte 0                 ; a command runs: 1, or 2 while the hook has an event of it
thinking:       .byte 0                 ; and it is a search
asked:          .byte 0                 ; to end it
cancelled:      .byte 0                 ;   and to play nothing
hit:            .byte 0                 ; ponder: the move that it expected has come
goal:           .byte 0                 ; the event with which it ends; 0: ponder
told:           .byte 0, 0, 0           ; best move and depth of the last INFO
callback_kept:  .byte 0, 0
rivals:         .byte 0
san_square:     .byte 0
game_memory_end:
