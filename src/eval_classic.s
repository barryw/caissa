; The evaluation of model/eval_classic.c, without a network: update, evaluation, setting up. It takes the place of
; eval.s in an image that is built with EVAL=classic.
;
; What it knows of a position:
;   mg_low to eg_high   by ply, the sums of the weights of the pieces on their squares, for the middlegame and the
;                       endgame. An update reads those of ply and writes those of ply + 1, so taking a move back
;                       costs nothing.
;   turn                by side, what makes a square of the board its number in SQUARE, by exclusive or: 0x70 for Black,
;                       7 with the own king on files a to d, 8 with the kings on two wings.
;   pawn_key, pawns, officers   once, for the position on the board: position.s changes them with the move and back.
;
; The sums are the model's with constants added, so that nearly every addition is of a small
; unsigned number: 16384 to both, and less a few points for each of White's knights, bishops
; and rooks, and more for Black's, which the tables MG and EG give back; Black's entries are
; subtracted. The weights in SQUARE have those constants: see model/classic_tables.h.
;
; When a king goes from one wing to the other, all weights are others, and the sums are made anew
; from the lists. When he goes back they are still there, and only turn has to be set.
;
; The state lasts from one call to the next, and eval_reset sets up all of it; each host call that searches or plays a
; move begins with that. The pawn cache is no part of it: what is found there is right in any game.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In.

        .include "layout.inc"
        .include "constants.inc"

; Scratch.
        .set summg, scratch
        .set sumeg, scratch+2
        .set left, scratch+4            ; pieces of the side not yet found
        .set slot, scratch+5            ; in the lists
        .set phase, scratch+6
        .set distance, scratch+7        ; between the sums
        .set part, scratch+9
        .set sign, scratch+11
        .set entry, scratch+12
        .set bishops, scratch+13

        .set MOST, 0x8000+10000         ; no score is beyond these
        .set LEAST, 0x8000-10000
; The two lists.
        .set squares, list_sq
        .set codes, list_piece

        .text
        .globl update_quiet, update_capture, pass_views, eval_reset, evaluate, evaluate_terms
        .globl castled_rook, taken_ep, promoted_pawn, set_turn
        .globl quiet_1, quiet_2, quiet_3, quiet_4, quiet_5, quiet_6, quiet_jump, change_jump
        .irp type, 1,2,3,4,5,6
        .globl plus_\type, minus_\type
        .endr

; ---- update ----

; update_quiet and update_capture are the ends of make: they write the sums of ply + 1 and pass the turn.
; In:  X = ply; undo_from, undo_to and undo_cap_slot of the move; the board and the lists after it.
; Out: ply and side; carry clear. Changes A, X, Y, V, scratch, change_from, and turn if a king changes his wing.
;
; Patched operands, written on every pass before they are used: the low bytes of the vectors at quiet_jump and
; change_jump.

; A sum of four bytes, op the weights of a type of piece on square Y. every: a weight can be negative, so
; that the carry says nothing after the first two bytes.
        .macro weights op, carry, type, every, from, to
        \carry
        .irp i, 0,1,2,3
        .if \i == 2 && \every
        \carry
        .endif
        \from \i
        \op SQUARE+512*(\type-1)+128*\i,y
        \to \i
        .endr
        .endm
        .macro lda_sum i
        lda mg_low+PLIES*\i,x
        .endm
        .macro sta_sum i
        sta mg_low+PLIES*\i,x
        .endm
        .macro sta_next i
        sta mg_low+PLIES*\i+1,x
        .endm
        .macro lda_part i
        lda summg+\i
        .endm
        .macro sta_part i
        sta summg+\i
        .endm
        .if mg_high != mg_low+PLIES || eg_low != mg_low+2*PLIES || eg_high != mg_low+3*PLIES
        .error "the sums must lie one behind the other"
        .endif

; What is added comes first, so that no sum on the way is below 0: for White that is the square reached, for
; Black, whose weights are subtracted, the one that he leaves.
update_quiet:
        ldy undo_to,x
        lda board,y
        asl
        sta quiet_jump+1
        lda side
        bne 1f
        lda undo_from,x
        eor turn
        sta change_from
        tya
        eor turn
        tay
quiet_jump:
        jmp (QUIET)
1:      tya
        eor turn_black
        sta change_from
        lda undo_from,x
        eor turn_black
        tay
        jmp quiet_jump

        .macro quiet type, every
quiet_\type:
        .if \type == KING
        tya
        eor change_from
        and #4
        bne other_wing
        .endif
        weights adc, clc, \type, \every, lda_sum, sta_part
        ldy change_from
        weights sbc, sec, \type, \every, lda_part, sta_next
        next_ply
        .endm

        quiet 1, 1
        quiet 2, 0
        quiet 3, 0
        quiet 4, 0
        quiet 5, 0
        quiet 6, 1

; The lists are those after the move, so a piece that he has captured is not in the sums, and one that castles is
; there already: update_capture has nothing left to do.
other_wing:
        jsr set_turn
        ldy undo_cap_slot,x
        inx
        cpy #KING_QUIET+1               ; or CASTLED
        bcc 1f
        pla
        pla
1:      jsr sum_all
        next_ply

update_capture:
        jsr update_quiet
        lda undo_cap_slot,x
        ora #0x80
        tay
        lda list_piece-0xA0,y
        inx
        eor #BLACK                      ; to take it off
        asl
        ora #CHANGE_LOW
        sta change_jump+1
        ldy side                        ; whose it is, by now
        lda undo_to-1,x
        eor turn,y
        tay
change_jump:
        jmp (QUIET+CHANGE_LOW)

; Adds the weights of a piece to the sums of ply X, or takes them off. In: X, Y = its square, turned. Out: carry clear.
; Keeps X, Y; changes A, V.
        .irp type, 1,2,3,4,5,6
plus_\type:
        weights adc, clc, \type, 1, lda_sum, sta_sum
        clc
        rts
minus_\type:
        weights sbc, sec, \type, 1, lda_sum, sta_sum
        clc
        rts
        .endr

; Puts the piece A, by its code, on the square change_from, for the sums of ply X alone, or takes it off. Out:
; carry clear. Keeps X; changes A, Y, V.
take_off:
        pha
        and #BLACK
        tay
        pla
        eor #BLACK
        jmp change
put_on:
        pha
        and #BLACK
        tay
        pla
change:
        asl
        ora #CHANGE_LOW
        sta change_jump+1
        lda change_from
        eor turn,y
        tay
        jmp change_jump

; What update_quiet and update_capture, which know of one piece that moves and one on the square it reaches, leave to
; be done in rare moves. After them: ply and side are those after the move. Out: carry clear. Change A, X, Y, V, scratch.

; The rook. When the king went to the c-file, he changed his wing, and all is done.
castled_rook:
        ldx ply
        ldy undo_to-1,x
        tya
        and #4
        beq 1f
        iny
        sty change_from
        lda side
        eor #BLACK+ROOK
        sta entry
        jsr take_off
        dec change_from
        dec change_from
        lda entry
        jmp put_on
1:      clc
        rts

; The pawn taken en passant was not on the square reached.
taken_ep:
        ldx ply
        lda undo_to-1,x
        sta change_from
        lda side
        ora #PAWN
        sta entry
        jsr put_on
        lda change_from
        eor #0x10
        sta change_from
        lda entry
        jmp take_off

; What left the seventh rank was a pawn, not what it has become.
promoted_pawn:
        ldx ply
        lda undo_from-1,x
        sta change_from
        ldy mv_to
        lda board,y
        jsr put_on
        lda side
        eor #BLACK+PAWN
        jmp take_off

; The end of make_null.
pass_views:
        ldx ply
        .irp i, 0,1,2,3
        lda_sum \i
        sta_next \i
        .endr
        next_ply

; ---- setting up ----

; turn, from the squares of the kings, the first in the lists. Keeps X, Y; changes A.
set_turn:
        lda squares
        eor squares+BLACK_LIST
        and #4
        asl
        sta turn_left                   ; 8 with the kings on two wings
        lda squares
        and #4
        eor #4
        beq 1f
        lda #7
1:      ora turn_left
        sta turn
        lda squares+BLACK_LIST
        and #4
        eor #4
        beq 1f
        lda #7
1:      ora turn_left
        ora #0x70
        sta turn_black
        rts

; The sums of ply X from the lists. In: turn. Keeps X; changes A, Y, V, slot, change_from.
sum_all:
        lda #<START_MG
        sta mg_low,x
        lda #>START_MG
        sta mg_high,x
        lda #<START_EG
        sta eg_low,x
        lda #>START_EG
        sta eg_high,x
        ldy #0
1:      sty slot
        lda squares,y
        bmi 2f                          ; captured or unused
        sta change_from
        lda codes,y
        beq 3f                          ; the end of a list
        jsr put_on
2:      ldy slot
        iny
        bne 1b                          ; always
3:      lda slot
        cmp #BLACK_LIST
        ldy #BLACK_LIST
        bcc 1b                          ; that was White's
        rts

; Sets up the evaluation of a position from its lists. For ply 0 only.
; In: ply = 0, lists. Out: all of its state. Changes A, X, Y, V, scratch.
eval_reset:
        lda #0
        ldx #4
1:      sta pawn_key,x                  ; and officers
        dex
        bpl 1b
        .if officers != pawn_key+4
        .error "officers must follow pawn_key"
        .endif
        ldx #19
1:      sta pawns,x
        dex
        bpl 1b
        tay
1:      sty slot
        lda squares,y
        bmi 3f
        lda codes,y
        beq 4f
        and #BLACK
        tax
        lda codes,y
        and #7
        cmp #PAWN
        beq 2f
        cmp #KING
        beq 3f
        lda officers
        clc
        adc OFFICER,x
        sta officers
        jmp 3f
2:      txa
        ora squares,y
        tax
        jsr toggle_pawn
3:      ldy slot
        iny
        bne 1b                          ; always
4:      lda slot
        cmp #BLACK_LIST
        ldy #BLACK_LIST
        bcc 1b
        jsr set_turn
        ldx #0
        jmp sum_all

; ---- evaluation ----

        .section .eval.code,"ax"

; Adds the entry A of the tables MG and EG to the sums, or subtracts it. The carry is clear.
        .macro plus
        tay
        lda summg
        adc MG,y
        sta summg
        bcc 1f
        inc summg+1
        clc
1:      lda sumeg
        adc EG,y
        sta sumeg
        bcc 2f
        inc sumeg+1
2:
        .endm
        .macro minus
        tay
        sec
        lda summg
        sbc MG,y
        sta summg
        bcs 1f
        dec summg+1
        sec
1:      lda sumeg
        sbc EG,y
        sta sumeg
        bcs 2f
        dec sumeg+1
2:
        .endm

; Own pawns on the three squares a step ahead of the king and the three after
; those, which on the king's file count 5.
        .macro shelter colour, king, forward, count
        ldx \king
        lda #SHELTER
        clc
        ldy board+\forward-1,x
        adc SHELTER_BESIDE_\colour,y
        ldy board+\forward,x
        adc SHELTER_AHEAD_\colour,y
        ldy board+\forward+1,x
        adc SHELTER_BESIDE_\colour,y
        ldy board+2*\forward-1,x
        adc SHELTER_BESIDE_\colour,y
        ldy board+2*\forward,x
        adc SHELTER_AHEAD_\colour,y
        ldy board+2*\forward+1,x
        adc SHELTER_BESIDE_\colour,y
        \count
        .endm

; Adds to A the squares of a line that are empty, and the one after them if it
; holds an enemy. Lines that begin with 2 empty squares go on in a subroutine, which
; both sides share: there is no room for all of it here.
        .macro line colour, name, step
        .irp i, 1,2
        ldy board+\i*\step,x
        bne 1f
        adc #1
        .endr
        jsr far_\name
1:      adc ENEMY_\colour,y
        .endm

        .macro far name, step
far_\name:
        .irp i, 3,4,5,6,7
        ldy board+\i*\step,x
        bne 1f
        adc #1
        .endr
1:      rts
        .endm

        .macro jump colour, step
        ldy board+\step,x
        adc LANDING_\colour,y
        .endm

; One side. first sets Y, from A = 0, and next moves it to the next slot: up or down,
; whichever finds the pieces before the pawns with the slots of the first position.
; The king is never reached.
        .macro side_pieces colour, code, own, enemy, first, next, squares, codes, count, uncount, ahead
        lda #0
        sta bishops
        \first
skip_\colour:
        \next
        lda \codes,y
        cmp #\code+PAWN
        beq skip_\colour
        ldx \squares,y
        bmi skip_\colour
        sty slot
        cmp #\code+ROOK
        bne 1f
        jmp rook_\colour
1:      bcc 2f
        inc phase               ; a queen
        jmp found_\colour
2:      cmp #\code+BISHOP
        beq bishop_\colour

        lda #KNIGHT_MOBILITY    ; the carry is clear
        .irp step, -33,-31,-18,-14,14,18,31,33
        jump \colour, \step
        .endr
        jmp count_\colour

bishop_\colour:
        ldy bishops
        inc bishops
        lda BISHOP_TABLE,y      ; the second one also gets the pair
        clc
        line \colour, south_west, -17
        line \colour, south_east, -15
        line \colour, north_west, 15
        line \colour, north_east, 17
        jmp count_\colour

rook_\colour:
        ldy FILE,x
        lda \own,y
        bne 1f
        lda \enemy,y
        bne 2f
        lda #ROOK_MOBILITY+30   ; open
        bne 3f
2:      lda #ROOK_MOBILITY+15   ; half open
        bne 3f
1:      lda #ROOK_MOBILITY
3:      clc
        line \colour, south, -16
        line \colour, west, -1
        line \colour, east, 1
        line \colour, north, 16
count_\colour:
        \count
found_\colour:
        lda #(\code^8)+PAWN     ; does a pawn attack it? HITS holds what that costs
        cmp board+\ahead-1,x
        beq 1f
        cmp board+\ahead+1,x
        bne 3f
1:      ldy slot
        lda \codes,y
        cmp #\code+ROOK
        lda #HITS
        adc #0
        \uncount
3:      ldy slot
        dec left
        beq 1f
        jmp skip_\colour
1:
        .endm

        far south_west, -17
        far south, -16
        far south_east, -15
        far west, -1
        far east, 1
        far north_west, 15
        far north, 16
        far north_east, 17

; What the runners of a side bring. X, Y and A are free, distance and sign too.
        .macro runner_side bits, pawns, own, enemy, op, carry, row
        lda \bits
        beq 9f
        ldx #9
1:      dex
        asl \bits
        bcc 1b
        ldy \pawns,x
        txa
        adc \row,y              ; the square ahead; the carry is set
        sta distance
        sec
        sbc \own
        tay
        lda DISTANCE,y
        asl a
        asl a
        asl a
        sta sign
        lda distance
        sec
        sbc \enemy
        tay
        lda DISTANCE,y
        ora sign
        tay
        \carry
        lda summg
        \op RUNNER,y
        sta summg
        lda summg+1
        \op RUNNER+64,y
        sta summg+1
        \carry
        lda sumeg
        \op RUNNER+128,y
        sta sumeg
        lda sumeg+1
        \op RUNNER+192,y
        sta sumeg+1
        lda \bits
        bne 1b
9:
        .endm

run:    lda cache+7*CACHE_ENTRIES,x
        sta part
        lda cache_black,x
        sta part+1
        runner_side part, pawns, squares, squares+BLACK_LIST, adc, clc, ROW_WHITE
        runner_side part+1, pawns+10, squares+BLACK_LIST, squares, sbc, sec, ROW_BLACK
        jmp no_runners

; What the search takes for the score of a position: that of evaluate_terms, but against a bare king that of
; evaluate_bare. In and Out as evaluate_terms.
1:      jmp evaluate_bare
evaluate:
        lda others
        beq 1b
        lda others+1
        beq 1b

; What the terms say of the position, for the side to move.
; In:  ply, side, the state of the evaluation, the board, the lists. Out: A = score + 0x8000, low byte; X = high
;      byte. Changes Y, V, scratch, the pawn cache.
evaluate_terms:
        lda pawn_key
        and #CACHE_ENTRIES-1
        tax
        lda pawn_key+1
        cmp cache,x
        bne 1f
        lda pawn_key+2
        cmp cache+CACHE_ENTRIES,x
        bne 1f
        lda pawn_key+3
        cmp cache+2*CACHE_ENTRIES,x
        beq cached
1:      jmp miss
cached: ldy ply
        clc
        lda mg_low,y
        adc cache+3*CACHE_ENTRIES,x
        sta summg
        lda mg_high,y
        adc cache+4*CACHE_ENTRIES,x
        sta summg+1
        clc
        lda eg_low,y
        adc cache+5*CACHE_ENTRIES,x
        sta sumeg
        lda eg_high,y
        adc cache+6*CACHE_ENTRIES,x
        sta sumeg+1

        lda cache+7*CACHE_ENTRIES,x
        ora cache_black,x
        beq no_runners
        jmp run
no_runners:
        ldx side                ; what the move is worth, with a constant in the start's sums
        clc
        lda summg
        adc MOVE_MG,x
        sta summg
        bcc 1f
        inc summg+1
        clc
1:      lda sumeg
        adc MOVE_EG,x
        sta sumeg
        bcc 1f
        inc sumeg+1
1:
        shelter WHITE, squares, 16, plus
        lda officers
        and #15
        sta phase
        sta left
        bne 1f
        jmp white_done
1:
        side_pieces WHITE, 0, pawns, pawns+10, "ldy #16", dey, squares, codes, plus, minus, 16
white_done:

        shelter BLACK, squares+BLACK_LIST, -16, minus
        lda officers
        lsr a
        lsr a
        lsr a
        lsr a
        bne 1f
        jmp black_done
1:      sta left
        clc
        adc phase
        sta phase
        side_pieces BLACK, 8, pawns+10, pawns, tay, iny, squares+BLACK_LIST, codes+BLACK_LIST, minus, plus, -16
black_done:

; Endgame sum plus distance * phase / 16, rounded towards the endgame sum:
; distance * phase / 16 = 256 * e * phase + 16 * f * phase + g * phase + h * phase / 16
; for the four hexadecimal digits e, f, g, h of the distance.
        ldx phase
        cpx #16
        bcs middlegame
        sec
        lda summg
        sbc sumeg
        sta distance
        lda summg+1
        sbc sumeg+1
        sta distance+1
        sta sign
        bpl 1f
        lda #1                  ; the carry is clear
        sbc distance
        sta distance
        lda #0
        sbc distance+1
        sta distance+1
1:      lda distance
        and #0xF0
        ora phase
        tax
        lda distance
        asl a
        asl a
        asl a
        asl a
        ora phase
        tay
        lda PRODUCT,x
        clc
        adc PRODUCT_16,y        ; at most 239
        sta part
        lda distance+1
        beq small
        asl a
        asl a
        asl a
        asl a
        ora phase
        tay
        lda distance+1
        and #0xF0
        ora phase
        tax
        lda PRODUCT,y
        lsr a
        lsr a
        lsr a
        lsr a
        clc
        adc PRODUCT,x
        sta part+1
        lda PRODUCT,y
        asl a
        asl a
        asl a
        asl a
        clc
        adc part
        sta part
        bcc 2f
        inc part+1
        bcs 2f
small:  sta part+1
2:
        lda sign
        bmi 1f
        clc
        lda sumeg
        adc part
        tay
        lda sumeg+1
        adc part+1
        bcc blended             ; always
middlegame:
        ldy summg
        lda summg+1
        bne blended             ; always
1:      sec
        lda sumeg
        sbc part
        tay
        lda sumeg+1
        sbc part+1

; Y and A hold White's score plus 16384.
blended:
        ldx side
        bne 1f
        clc
        adc #64
        tax
        jmp 2f
1:      sta part+1
        sty part
        sec
        lda #0
        sbc part
        tay
        lda #0xC0
        sbc part+1
        tax
2:      cmp #>(LEAST+0x100)
        bcc limit_below
        cmp #>MOST
        bcs limit_above
3:      tya
        rts

; To -10000 to 10000.
limit_above:
        bne 1f
        cpy #<MOST
        bcc 3b
1:      lda #<MOST
        ldx #>MOST
        rts
limit_below:
        cmp #>LEAST
        bne 1f
        cpy #<LEAST
        bcs 3b
1:      lda #<LEAST
        ldx #>LEAST
        rts

; ---- pawn terms ----

; One file of one side. Y is its pawns, plus 64 if they are isolated and 128 if the
; first is passed. STOPS has the enemy pawns, in ranks of their own side, that stop
; it. runners gets a bit for a passed pawn from the fourth rank on.
        .macro file own, enemy, op, carry, runners
        ldy \own,x
        beq 3f
        lda \enemy-1,x
        ora \enemy,x
        ora \enemy+1,x
        and STOPS,y
        bne 1f
        cpy #4
        bcc 4f
        lda FILE_BIT,x
        ora \runners
        sta \runners
4:      tya
        ora #128
        tay
1:      lda \own-1,x
        ora \own+1,x
        bne 2f
        tya
        ora #64
        tay
2:      \carry
        lda part
        \op FILE_VALUE,y
        sta part
        lda part+1
        \op FILE_VALUE+256,y
        sta part+1
        \carry
        lda distance
        \op FILE_VALUE+512,y
        sta distance
        lda distance+1
        \op FILE_VALUE+768,y
        sta distance+1
3:
        .endm

miss:   stx entry
        lda #0
        sta part                ; middlegame
        sta part+1
        sta distance            ; endgame
        sta distance+1
        sta phase               ; runners, White's and Black's
        sta slot
        ldx #8
next_file:
        file pawns, pawns+10, adc, clc, phase
        file pawns+10, pawns, sbc, sec, slot
        dex
        beq 1f
        jmp next_file
1:
        ldx entry
        .irp i, 0,1,2
        lda pawn_key+1+\i
        sta cache+CACHE_ENTRIES*\i,x
        .endr
        lda part
        sta cache+3*CACHE_ENTRIES,x
        lda part+1
        sta cache+4*CACHE_ENTRIES,x
        lda distance
        sta cache+5*CACHE_ENTRIES,x
        lda distance+1
        sta cache+6*CACHE_ENTRIES,x
        lda phase
        sta cache+7*CACHE_ENTRIES,x
        lda slot
        sta cache_black,x
        jmp cached
