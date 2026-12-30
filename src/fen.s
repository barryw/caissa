; A new game: a position from a text in Forsyth-Edwards notation, or from its bytes.
;
; Both ways lead over start_position, 70 bytes as set_board takes them, and load_start, which looks whether
; a game can come to that and sets it up. take_back begins there too. So the lists, which are made from
; a8 to h8 first, and all else are the same whatever way a position came.
;
; set_fen takes and refuses what pos_from_fen of the model does, and corrects the same things. The text is
; not to be trusted: it is ASCII and ends with a 0, but a character is read only when all before it
; were right, and 255 characters are the most. Nothing it says, nor any 70 bytes, can put a write outside the
; core's memory. What is refused leaves no position.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"
        .include "constants.inc"

        .section .host,"ax"
        .globl init, set_fen, set_board, load_start

; The search's part of the zero page is free here, but nodes, where take_back counts. What scratch is for:
; key_piece, attack_scan, set_ep.
        .set text, alpha                ; address of what the host gave
        .set index, alpha               ; in start_position
        .set square, beta
        .set number, window             ; 2 bytes
        .set sum, window+2              ; 2 bytes
        .set empties, depth
        .set began, depth
        .set colour, depth
        .set type, square
        .if CLASSIC
        .set spare, pawns
        .else
        .set spare, acc_high
        .endif
                                        ; by piece: how many more a side can have, without one from a
                                        ;   pawn; at 0 and BLACK, how many pawns it has for them
        .set last, spare+7              ; and with BLACK: the last entry in the side's list

; What follows the board in start_position.
        .set start_side, start_position+64      ; 0: White, anything else: Black
        .set start_castle, start_position+65    ; bit 0 White short, 1 long, 2 and 3 Black; no other bit counts
        .set start_ep, start_position+66        ; the square passed; off the board: none
        .set start_clock, start_position+67
        .set start_move, start_position+68      ; 2 bytes

START:  .ascii "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w "
RIGHTS: .ascii "KQkq - 0 1"
        .byte 0

; set_board and set_fen differ by the carry, which enter keeps.
init:
        php
        clc
        jsr enter
        lda #<START
        ldx #>START
        bne 2f                          ; always
set_board:
        php
        sec
        bcs 1f                          ; always
set_fen:
        php
        clc
1:      jsr enter
        lda IN
        ldx IN+1
2:      jsr new_game
        jmp leave

; In: A, X = address, carry set: of 70 bytes. Out: A = the status.
new_game:
        sta text
        stx text+1
        ldy #0                          ; place in the text
        sty VALID
        bcc read_text
        ldy #BOARD_SIZE-1
1:      lda (text),y
        sta start_position,y
        dey
        bpl 1b
        jmp load_start

; ---- the text ----

read_text:
        ldx #0                          ; place in start_position
read_board:
        lda (text),y
        sec
        sbc #'1'
        cmp #8
        bcs read_piece
        sta empties                     ; less one
        txa
        and #7
        beq 1f
        lda start_position-1,x          ; two numbers in a row?
        beq bad
1:      lda #0
        sta start_position,x
        inx
        dec empties
        bmi next_place
        txa
        and #7
        bne 1b
        beq bad                         ; always: too many
read_piece:
        stx square
        lda (text),y
        and #0xDF                       ; a small letter as a capital
        ldx #KING
1:      cmp LETTERS-1,x
        beq 2f
        dex
        bne 1b
        beq bad                         ; always
2:      stx empties
        lda (text),y
        and #0x20                       ; small: BLACK
        lsr
        lsr
        ora empties
        ldx square
        sta start_position,x
        inx
next_place:
        iny
        txa
        and #7
        bne read_board
        lda (text),y                    ; the rank is full
        iny
        cpx #64
        beq 1f
        cmp #'/'
        beq read_board
bad:    lda #BAD_POSITION
        rts
1:      cmp #' '
        bne bad

        lda (text),y
        iny
        eor #'w'
        beq 1f
        cmp #'w'^'b'
        bne bad
1:      sta start_side
        jsr read_space

        ldx #0
        stx start_castle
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
        bit start_castle
        bne bad_field                   ; twice
        ora start_castle
        sta start_castle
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
        beq 1f                          ; as a square it is off the board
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
1:      sta start_ep
        jsr read_space

        jsr read_number
        cmp #' '^'0'
        bne bad_field
        iny
        lda number
        ldx number+1
        beq 1f
        lda #255
1:      sta start_clock
        jsr read_number
        cmp #'0'
        bne bad_field
        lda number
        sta start_move
        lda number+1
        sta start_move+1

; ---- the position ----

; Sets up the position in start_position, whatever that holds. The game is a new one: log, history and table
; are empty. Out: A = the status. Keeps nodes.
load_start:
        ldx #work_page_end-edge_below
        lda #EDGE                       ; which is NO_SLOT too
1:      sta edge_below-1,x
        dex
        bne 1b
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
        sta index

; The pieces go to the board and into the lists, their hash keys into key. If no game can give a side these, the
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
        ldx index
        inc index
        lda start_position,x
        sta board,y
        beq 7f
        cmp #16
        bcs bad_board                   ; no code of a piece, as 7, 8 and 15 below
        tax
        and #BLACK
        sta colour
        txa
        and #7
        sta type
        cmp #KING
        beq 5f
        bcs bad_board
        cmp #PAWN
        bcc bad_board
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

        lda start_side
        beq 1f
        lda #BLACK
1:      sta side
        ldy list_sq                     ; the other king must not be attacked
        eor #BLACK
        beq 1f
        ldy list_sq+BLACK_LIST
1:      clv
        jsr attack_scan
        bcs bad_board

        lda start_castle
        and #0x0F
        sta castle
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
        lda start_ep
        tay
        and #0xF8                       ; off the board it is not the rank
        ldx side
        beq 1f
        eor #0x70                       ; the third rank to the sixth
1:      cmp #0x50
        bne 2f
        lda board,y                     ; empty?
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
        lda start_clock
        sta halfmoves
        lda start_move
        sta fullmove
        lda start_move+1
        sta fullmove+1
        ora start_move
        bne 1f
        inc fullmove                    ; there is no move 0
1:
        jsr search_clear                ; A = X = 0
        sta LOG_COUNT
        sta LOG_COUNT+1
        inx
        stx VALID
        rts                             ; A = DONE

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

        .text
; Reads one that must be there. In and Out: Y.
read_space:
        lda (text),y
        iny
        cmp #' '
        beq 1f
        jmp give_up
1:      rts
