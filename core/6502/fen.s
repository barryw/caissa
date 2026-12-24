; A new game: a position from a text in Forsyth-Edwards notation.
;
; set_fen takes and refuses what pos_from_fen of the model does, and corrects the same things. The text is
; not to be trusted: it is ASCII and ends with a 0, but a character is read only when all before it
; were right, and 255 characters are the most. Nothing it says can put a write outside the
; core's memory. A refused text leaves no position.
;
; The pieces go to the board as they are read. The lists are made from the board afterwards, a8 to h8
; first, which is the order of the text: so they do not depend on how the board was filled.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"
        .include "constants.inc"

        .section .host,"ax"
        .globl init, set_fen, read_board, position_from_board

; The search's part of the zero page is free here. What scratch is for: key_piece, attack_scan, set_ep.
        .set text, alpha                ; address
        .set square, beta
        .set given_ep, beta+1
        .set number, window             ; 2 bytes
        .set sum, window+2              ; 2 bytes
        .set empties, depth
        .set began, depth
        .set colour, depth
        .set type, square
        .set spare, acc_high            ; by piece: how many more a side can have, without one from a
                                        ;   pawn; at 0 and BLACK, how many pawns it has for them
        .set last, spare+7              ; and with BLACK: the last entry in the side's list

START:  .ascii "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w "
RIGHTS: .ascii "KQkq - 0 1"
        .byte 0

init:
        php
        jsr enter
        lda #<START
        ldx #>START
        bne 1f                          ; always
set_fen:
        php
        jsr enter
        lda IN
        ldx IN+1
1:      jsr new_game
        jmp leave

; Out: A = the status.
new_game:
        sta text
        stx text+1
        ldy #0                          ; place in the text
        sty VALID

        ldx #work_page_end-edge_below
        lda #EDGE                       ; which is NO_SLOT too
1:      sta edge_below-1,x
        dex
        bne 1b

; ---- the text ----

        ldx #0x70                       ; a8
read_board:
        lda (text),y
        sec
        sbc #'1'
        cmp #8
        bcs read_piece
        sta empties                     ; less one
        lda board-1,x                   ; two numbers in a row? Beside the board nothing is 0
        beq bad
1:      txa
        and #8
        bne bad                         ; too many
        sta board,x
        inx
        dec empties
        bpl 1b
        bmi next_place                  ; always
read_piece:
        stx square
        lda (text),y
        and #0xDF                       ; a small letter as a capital
        ldx #KING
1:      cmp LETTERS-1,x
        beq 2f
        dex
        bne 1b
bad:    lda #BAD_POSITION
        rts
2:      stx empties
        lda (text),y
        and #0x20                       ; small: BLACK
        lsr
        lsr
        ora empties
        ldx square
        sta board,x
        inx
next_place:
        iny
        txa
        and #8
        beq read_board
        lda (text),y                    ; the rank is full
        iny
        cpx #8
        beq 1f
        cmp #'/'
        bne bad
        txa
        sbc #0x18
        tax
        bpl read_board                  ; always
1:      cmp #' '
        bne bad

        lda (text),y
        iny
        eor #'w'
        beq 1f
        eor #'w'^'b'
        bne bad
        lda #BLACK
1:      sta side
        jsr read_space

        ldx #0
        stx castle
        lda (text),y
        cmp #'-'
        beq 5f
1:      ldx #3
2:      cmp RIGHTS,x
        beq 3f
        dex
        bpl 2b
bad_field:
        lda #BAD_POSITION
        rts
3:      lda #0                          ; 1 << X
        sec
4:      rol
        dex
        bpl 4b
        bit castle
        bne bad_field                   ; twice
        ora castle
        sta castle
        iny
        lda (text),y
        cmp #' '
        bne 1b
        dey
5:      iny
        jsr read_space

        lda (text),y
        iny
        cmp #'-'
        beq 1f                          ; as a square it is off the board: no capture there
        sec
        sbc #'a'
        cmp #8
        bcs bad_field
        sta square
        lda (text),y
        iny
        sec
        sbc #'1'
        cmp #8
        bcs bad_field
        asl
        asl
        asl
        asl
        ora square
1:      sta given_ep
        jsr read_space

        jsr read_number
        cmp #' '^'0'
        bne bad_field
        iny
        lda number
        ldx number+1
        beq 1f
        lda #255
1:      sta halfmoves
        jsr read_number
        cmp #'0'
        bne bad_field
        ldx number+1
        stx fullmove+1
        lda number
        bne 1f
        cpx #0
        bne 1f
        lda #1
1:      sta fullmove

; ---- what the board says ----

; In: board, side, castle, given_ep, halfmoves, fullmove.
position_from_board:
        ldx #16
        lda #LIST_END
1:      sta list_sq,x
        sta list_sq+BLACK_LIST,x
        lda #0
        sta list_piece,x
        sta list_piece+BLACK_LIST,x
        lda #NONE
        dex
        bpl 1b
        stx ep                          ; NONE
        jsr clear_key                   ; A = 0
        sta ply
        sta reversibles

; The pieces go into the lists and their hash keys into key. If no game can give a side these, the
; position is bad; so there are never more than the 15 a list has room for, and one king.
        ldx #7
1:      lda SPARE,x
        sta spare,x
        sta spare+BLACK,x
        dex
        bpl 1b
        lda #BLACK_LIST
        sta last+BLACK
        ldy #0x70
collect:                                ; Y = square
        lda board,y
        beq 7f
        tax
        and #BLACK
        sta colour
        txa
        and #7
        sta type
        cmp #KING
        beq 5f
        cmp #PAWN
        bne 3f
        tya
        adc #0x0F                       ; and the carry
        and #0x60
        beq bad_board                   ; on a last rank
3:      dec spare,x
        bpl 4f
        ldx colour
        dec spare,x                     ; a pawn must have become this
        bmi bad_board
4:      ldx colour
        inc last,x
        lda last,x
        bne 6f                          ; always
bad_board:
        lda #BAD_POSITION
        rts
5:      dec spare,x
        bmi bad_board
        lda colour
        beq 6f
        lda #BLACK_LIST
6:      tax                             ; its place in the lists
        tya
        sta list_sq,x
        lda board,y
        sta list_piece,x
        txa
        clc
        adc #0xA0
        sta slots,y
        tya
        ora colour
        tay
        lda type
        jsr key_piece
        tya
        and #0x77
        tay
7:      iny
        tya
        and #8
        beq collect
        tya
        sec
        sbc #0x18
        tay
        bpl collect
        lda spare+KING
        ora spare+BLACK+KING
        bne bad_board                   ; a king is missing
        lda last
        sta others
        lda last+BLACK                  ; the carry is clear
        sbc #BLACK_LIST-1
        sta others+1
        lda #<JOINED_CENTRE             ; the carry is set, and stays so
        sbc list_sq
        sta king_w
        lda #<JOINED_CENTRE
        sbc list_sq+BLACK_LIST
        sta king_b
        lda #>JOINED
        sta king_w+1
        sta king_b+1

        ldy list_sq                     ; the other king must not be attacked
        lda side
        eor #BLACK
        beq 1f
        ldy list_sq+BLACK_LIST
1:      clv
        jsr attack_scan
        bcs bad_board

        ldx #5                          ; rights need king and rook at home
1:      ldy HOME,x
        lda board,y
        cmp AT_HOME,x
        beq 2f
        tya
        jsr rights_lost
        eor #0xFF
        and castle
        sta castle
2:      dex
        bpl 1b

        .irp k, 0,1,2,3
        lda key+\k
        sta now_hash+PAST*\k
        .endr
        inx                             ; the ply, 0
        ldy castle
        jsr key_state
        lda side
        beq 1f
        ldy #KEY_BLACK
        jsr key_state
1:

; En passant: after two squares by a pawn, and if a capture is legal.
        lda given_ep
        tay
        and #0x70
        ldx side
        beq 1f
        eor #0x70                       ; the third rank to the sixth
1:      cmp #0x50
        bne 2f
        lda board,y                     ; empty? Off the board it is a slot, never 0
        bne 2f
        tya
        eor #0x10
        tax
        lda side
        eor #BLACK+PAWN
        cmp board,x                     ; the pawn that moved
        bne 2f
        stx mv_to
        txa
        eor #0x20
        tax
        lda board,x                     ; and came from here
        bne 2f
        jsr set_ep
2:
        jsr search_clear
        inc VALID
        lda #DONE
        rts

give_up:                                ; of a part of new_game, for all of it
        pla
        pla
        lda #BAD_POSITION
        rts

; Reads digits. In: Y. Out: Y = the place after them, A = what is there, EOR '0'; number, which stops at
; 65535. Changes X, C, V.
read_number:
        lda #0
        sta number
        sta number+1
        sty began
1:      lda (text),y
        eor #'0'
        cmp #10
        bcs 5f
        sta sum
        lda #0
        sta sum+1
        ldx #10
2:      lda sum
        clc
        adc number
        sta sum
        lda sum+1
        adc number+1
        sta sum+1
        bcs 3f
        dex
        bne 2b
        tax
        lda sum
        bcc 4f                          ; always
3:      lda #0xFF
        tax
4:      sta number
        stx number+1
        iny
        bne 1b
        beq give_up                    ; always: too long
5:      cpy began
        beq give_up                    ; no digit
        rts

        .section .text.front,"ax"       ; what fills the page of the header

HOME:   .byte 0x00, 0x04, 0x07, 0x70, 0x74, 0x77
AT_HOME:
        .byte ROOK, KING, ROOK, ROOK+BLACK, KING+BLACK, ROOK+BLACK

        .text                           ; the last before JOINED's page, which it fills
; Reads one that must be there. In and Out: Y.
read_space:
        lda (text),y
        iny
        cmp #' '
        beq 1f
        jmp give_up
1:      rts
