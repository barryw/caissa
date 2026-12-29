; The evaluation of Classic for the 6502, to measure its cost before the port: the engine does not have it.
; classic_timing.c runs it beside the model. ENTRIES is the size of the pawn cache.
;
; add, remove   A = 0x88 square, Y = piece code
; reset         the state from the lists; a king that goes from one wing to the other needs it
; eval          score in A (low) and X (high)
;
; The state is that of eval_classic.c with constants added, so that nearly every
; addition below is of a small unsigned number: 16384 to both sums, and less a
; few points for each of White's knights, bishops and rooks, and more for Black's,
; which the mobility tables give back; Black's entries are subtracted.
; classic_timing writes tables.inc with those constants already in the weights.
;
; Beside it, updates keep two things that evaluation would have to search for:
;   pieces    knights, bishops, rooks and queens, White's in the low half
;   pawns     by side and file, the ranks of its pawns as bits, 0 for its second;
;             an empty file at either edge
;   flip      by piece code, what turns a square of the board into one of SQUARE
;
; The position provides board, with no piece code but 7, which stands for the
; edge, on the squares outside that a king or a piece can look at, and the lists.

        .include "tables.inc"

        .set PAWN, 1
        .set BISHOP, 3
        .set ROOK, 4
        .set BLACK, 8

; State.
        .set mg, 2
        .set eg, 4
        .set key, 6             ; 4 bytes
        .set pieces, 10
; Evaluation only.
        .set summg, 11
        .set sumeg, 13
        .set left, 15           ; pieces of the side not yet found
        .set slot, 16
        .set phase, 17
        .set distance, 18       ; between the sums
        .set part, 20
        .set sign, 22
        .set entry, 23
        .set bishops, 24
        .set zp_end, 25
        .globl mg, eg, key, pieces, pawns, zp_end, add, remove, eval
        .globl side, board, squares, codes, cache, flip, reset

        .text

; ---- update ----

        .macro sums op, carry, type, every
        \carry
        lda mg
        \op SQUARE+512*(\type-1),x
        sta mg
        lda mg+1
        \op SQUARE+512*(\type-1)+128,x
        sta mg+1
        .if \every              ; else the carry is as it was: the weights are positive
        \carry
        .endif
        lda eg
        \op SQUARE+512*(\type-1)+256,x
        sta eg
        lda eg+1
        \op SQUARE+512*(\type-1)+384,x
        sta eg+1
        .endm

        .macro officer name, op, carry, type, count
\name:  sums \op, \carry, \type, 0
        lda pieces
        adc \count,y
        sta pieces
        rts
        .endm

; Every routine starts in this page.
        .p2align 8
routines:
plus1:  jmp plus_pawn
minus1: jmp minus_pawn
plus6:  jmp plus_king
minus6: jmp minus_king
minus5: jmp minus_queen
        officer plus2, adc, clc, 2, COUNT_PLUS
        officer minus2, sbc, sec, 2, COUNT_MINUS
        officer plus3, adc, clc, 3, COUNT_PLUS
        officer minus3, sbc, sec, 3, COUNT_MINUS
        officer plus4, adc, clc, 4, COUNT_PLUS
        officer minus4, sbc, sec, 4, COUNT_MINUS
        officer plus5, adc, clc, 5, COUNT_PLUS
        officer minus_queen, sbc, sec, 5, COUNT_MINUS

plus_king:
        sums adc, clc, 6, 1
        rts
minus_king:
        sums sbc, sec, 6, 1
        rts
plus_pawn:
        sums adc, clc, PAWN, 1
        bcc pawn                ; always
minus_pawn:
        sums sbc, sec, PAWN, 1
pawn:   txa                     ; the square of the board again, Black's 8 further
        eor flip,y
        ora COLOUR,y
        tax
        .irp i, 0,1,2,3
        lda key+\i
        eor PAWN_KEY+128*\i,x
        sta key+\i
        .endr
        ldy FILE,x
        lda pawns,y
        eor RANK,x
        sta pawns,y
        rts

        .macro update name, vector
\name:  eor flip,y
        tax
        lda \vector,y
        sta 1f+1
1:      jmp routines
        .endm

        update add, ADD
        update remove, REMOVE

reset:  lda squares
        eor squares+16
        and #4
        asl a
        sta part                ; 8 with the kings on two wings
        lda squares
        and #4
        eor #4
        beq 1f
        lda #7
1:      ora part
        ldx #5
1:      sta flip+1,x
        dex
        bpl 1b
        lda squares+16
        and #4
        eor #4
        beq 1f
        lda #7
1:      ora part
        ora #0x70
        ldx #5
1:      sta flip+9,x
        dex
        bpl 1b
        lda #<START_MG
        sta mg
        lda #>START_MG
        sta mg+1
        lda #<START_EG
        sta eg
        lda #>START_EG
        sta eg+1
        lda #0
        sta pieces
        .irp i, 0,1,2,3
        sta key+\i
        .endr
        ldx #19
1:      sta pawns,x
        dex
        bpl 1b
        ldy #31
1:      lda squares,y
        bmi 2f
        sty slot
        ldx codes,y
        sta part
        txa
        tay
        lda part
        jsr add
        ldy slot
2:      dey
        bpl 1b
        rts

; ---- evaluation ----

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
        ldy mos16(board+\forward-1),x
        adc SHELTER_BESIDE_\colour,y
        ldy mos16(board+\forward),x
        adc SHELTER_AHEAD_\colour,y
        ldy mos16(board+\forward+1),x
        adc SHELTER_BESIDE_\colour,y
        ldy mos16(board+2*\forward-1),x
        adc SHELTER_BESIDE_\colour,y
        ldy mos16(board+2*\forward),x
        adc SHELTER_AHEAD_\colour,y
        ldy mos16(board+2*\forward+1),x
        adc SHELTER_BESIDE_\colour,y
        \count
        .endm

; Adds to A the squares of a line that are empty, and the one after them if it
; holds an enemy. Lines that begin with 2 empty squares go on in a subroutine, which
; both sides share: there is no room for all of it here.
        .macro line colour, name, step
        .irp i, 1,2
        ldy mos16(board+\i*\step),x
        bne 1f
        adc #1
        .endr
        jsr far_\name
1:      adc ENEMY_\colour,y
        .endm

        .macro far name, step
far_\name:
        .irp i, 3,4,5,6,7
        ldy mos16(board+\i*\step),x
        bne 1f
        adc #1
        .endr
1:      rts
        .endm

        .macro jump colour, step
        ldy mos16(board+\step),x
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
        cmp mos16(board+\ahead-1),x
        beq 1f
        cmp mos16(board+\ahead+1),x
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

run:    lda cache+7*ENTRIES,x
        sta part
        lda cache+8*ENTRIES,x
        sta part+1
        runner_side part, pawns, squares, squares+16, adc, clc, ROW_WHITE
        runner_side part+1, pawns+10, squares+16, squares, sbc, sec, ROW_BLACK
        jmp no_runners

eval:   lda key
        and #ENTRIES-1
        tax
        lda key+1
        cmp cache,x
        bne 1f
        lda key+2
        cmp cache+ENTRIES,x
        bne 1f
        lda key+3
        cmp cache+2*ENTRIES,x
        beq hit
1:      jmp miss
hit:    clc
        lda mg
        adc cache+3*ENTRIES,x
        sta summg
        lda mg+1
        adc cache+4*ENTRIES,x
        sta summg+1
        clc
        lda eg
        adc cache+5*ENTRIES,x
        sta sumeg
        lda eg+1
        adc cache+6*ENTRIES,x
        sta sumeg+1

        lda cache+7*ENTRIES,x
        ora cache+8*ENTRIES,x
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
        lda pieces
        and #15
        sta phase
        sta left
        bne 1f
        jmp white_done
1:
        side_pieces WHITE, 0, pawns, pawns+10, "ldy #16", dey, squares, codes, plus, minus, 16
white_done:

        shelter BLACK, squares+16, -16, minus
        lda pieces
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
        side_pieces BLACK, 8, pawns+10, pawns, tay, iny, squares+16, codes+16, minus, plus, -16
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
        sec
        sbc #64
        jmp 2f
1:      sta part+1
        sty part
        sec
        lda #0
        sbc part
        tay
        lda #64
        sbc part+1
2:      tax
        clc
        adc #39
        cmp #78
        bcs limit               ; not within -9984 to 9983
3:      tya
        rts

; To -10000 to 10000.
limit:  txa
        bmi 1f
        cpy #<10001
        sbc #>10001
        bcc 3b
        ldy #<10000
        ldx #>10000
        bne 3b
1:      cpy #<-10000
        sbc #>-10000
        bcs 3b
        ldy #<-10000
        ldx #>-10000
        bne 3b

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
        lda key+1+\i
        sta cache+ENTRIES*\i,x
        .endr
        lda part
        sta cache+3*ENTRIES,x
        lda part+1
        sta cache+4*ENTRIES,x
        lda distance
        sta cache+5*ENTRIES,x
        lda distance+1
        sta cache+6*ENTRIES,x
        lda phase
        sta cache+7*ENTRIES,x
        lda slot
        sta cache+8*ENTRIES,x
        jmp hit

        .section .rodata
        weights
        tables
; Low bytes of the routines, by piece code: adding a black piece subtracts.
        .macro vectors white, black
        .byte 0
        .irp type, 1,2,3,4,5,6
        .byte \white\type@mos16lo
        .endr
        .byte 0, 0
        .irp type, 1,2,3,4,5,6
        .byte \black\type@mos16lo
        .endr
        .byte 0
        .endm
ADD:    vectors plus, minus
REMOVE: vectors minus, plus

        .section .shared,"a"    ; the position's hash has these keys too
        .p2align 7
        keys

        .section .work,"aw",@nobits
        .p2align 6
cache:  .space 9*ENTRIES             ; lock, middlegame, endgame, runners
pawns:  .space 20
flip:   .space 15

        .section .position,"aw",@nobits
        .p2align 8
        .space 64
board:  .space 128
        .space 64
squares: .space 32              ; list_sq
codes:  .space 32               ; list_piece
side:   .space 1
