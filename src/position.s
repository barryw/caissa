; Make, unmake, passing, playing a game move, repetition.
;
; make is one path for all moves, split where moves differ: quiet and capture, then a block for
; each type of piece that moves, reached by JMP () through a table that has twice the piece
; code. Within a block the addresses of the hash keys and of the rows of the network are
; constants. Castling, en passant and promotions leave it for code of their own,
; which is short rather than fast.
;
; As little as possible is taken back:
;  - the hash, both clocks and the accumulators are kept for every ply, so make writes those of
;    ply + 1 from those of ply and unmake does nothing;
;  - what the piece was is on the board, and what was captured is still in the lists.
;
; With CLASSIC the evaluation is that of eval_classic.s: a move needs no rows, and what is not kept for
; every ply, the pawns and the count of officers, is changed here, when the move is made and when it is taken back.
;
; undo_cap_slot tells unmake the kind of move, with names from layout.inc:
;       NO_SLOT         quiet
;       KING_QUIET      quiet, by the king
;       other, bit 7    capture: the slot of the captured piece
;       PROMOTED        promotion without capture
;       CASTLED         castling
;       other, no bit 7 promotion with capture or en passant: that slot without its bit 7
;
; The overflow flag says from the start of make to the end of the block for the piece that it is
; a capture. Until then nothing may add or subtract with ADC or SBC.
;
; Patched operand, written on every pass before it is used: the low byte of the vector at
; make_jump.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"
        .include "constants.inc"

; Scratch besides that of layout.inc. What shares a byte is never wanted at the same time.
        .set row_base, scratch+12
        .set rook_home, scratch+4
        .set rook_castled, scratch+5
        .set from_index, scratch+6
        .set to_index, scratch+7
        .set pushed_from, key           ; not scratch itself, which en_passant takes
        .set pushed_to, key+1
        .set back, scratch              ; unmake: the square the piece returns to
        .set taken, scratch+1
        .set oldest, scratch

        .text
        .globl make, unmake, make_null, unmake_null, commit, is_repetition
        .irp t, 1,2,3,4,5,6
        .globl moved_\t
        .endr
        .globl update_late
        .globl clear_key, key_piece, key_state, rights_lost, set_ep      ; for fen.s
        .globl repeats_again                     ; for api.s
        .globl make_jump, position_end, unmake_board, CASTLE_LOST
        .if CLASSIC
        .globl toggle_pawn                       ; for eval_classic.s
        .else
        .globl set_row
        .endif

; The piece that moves takes its slot along. In: X = from, Y = to. Out: A = piece; X, Y as before.
; The from square is left for the caller to empty.
        .macro shift_piece from
        lda slots,x
        sta slots,y
        tax
        tya
        sta list_sq-0xA0,x
        ldx \from
        lda board,x
        sta board,y
        .endm

        .macro empty_square             ; X
        lda #NO_SLOT
        sta slots,x
        lda #0
        sta board,x
        .endm

; ---- make ----

; Makes a pseudo-legal move of the side to move.
; In:  mv_from, mv_to, mv_code; ply < 32; the whole position.
; Out: the position after the move, but its evaluation may wait: see seen in layout.inc; mv_to as
;      in_check_after wants it. The carry is set after an en passant capture, for which in_check
;      must be called instead. checker is left to the caller. Changes A, X, Y, V, scratch, the
;      patched operands.
make_ep:
        jmp make_with_ep
make:
        ldx ply
        lda castle
        sta undo_castle,x
        lda ep
        sta undo_ep,x
        bpl make_ep
; X = ply, and no en passant is possible.
make_go:
        lda mv_from
        sta undo_from,x
        lda mv_code
        sta undo_to,x
        ldy mv_to
        lda slots,y
        sta undo_cap_slot,x
        cmp #NO_SLOT                    ; a slot is not below it: the carry is set
        bne capture
        lda reversibles,x
        adc #0                          ; and one; never over 132, so the carry is clear
        sta reversibles+1,x
        lda halfmoves,x
        adc #1
        bcs clock_full
clock_set:
        sta halfmoves+1,x
        clv
relocate:                               ; Y = to
        ldx mv_from
        shift_piece mv_from
        asl                             ; clears the carry, which stays so to the rows
        sta make_jump+1
        empty_square
        txa
        ora side
        tax
        tya
        ora side
        tay
make_jump:
        jmp (MAKE_VECTORS)              ; X = from, Y = to, as the hash keys and rows have it

clock_full:                             ; stops at 255
        lda #255
        clc
        bne clock_set                   ; always

; The captured piece leaves its list; its square is about to be taken.
capture:
        tax                             ; its slot
        lda #NONE
        sta list_sq-0xA0,x
        lda list_piece-0xA0,x
        and #7
        sta kept
        cpx #BLACK_SLOT+0x80
        bcs 1f
        dec others
        bcc 2f                          ; always
1:      dec others+1
2:      ldx ply
        lda #0
        sta reversibles+1,x
        sta halfmoves+1,x
        bit set_overflow
        jmp relocate
set_overflow:
        .byte 0x40

; The same for the rare moves, and empties the square. In: X = from, Y = to. Keeps both.
shift:
        stx pointer
        shift_piece pointer
        empty_square
        rts

; ---- the piece that moves ----

        .macro key_block type
        .irp k, 0,1,2,3
        lda HASH_KEYS+128*(\type-1)+\k,x
        eor HASH_KEYS+128*(\type-1)+\k,y
        sta key+\k
        .endr
        .endm

        .if CLASSIC
        .macro row_page type
        .endm
        .macro rows
        .endm
        .else
        .macro row_page type
        lda #>(WEIGHT_ROWS+0x400*(\type-1))
        .endm

; The rows of the squares a piece leaves and reaches. A = their page, carry clear.
        .macro rows
        sta row_base
        adc ROW_PAGE,x
        sta from_row+1
        sta from_row_2+1
        lda row_base
        adc ROW_PAGE,y
        sta to_row+1
        sta to_row_2+1
        lda ROW_LOW,x
        sta from_row
        eor other_half
        sta from_row_2
        lda ROW_LOW,y
        sta to_row
        eor other_half
        sta to_row_2
        .endm
        .endif

        .macro moved type
moved_\type:
        key_block \type
        row_page \type
        bvs to_capture_\type
        jmp quiet_finish
to_capture_\type:
        jmp capture_finish
        .endm

        moved 2
        moved 3
        moved 4
        moved 5

        .if CLASSIC
; Of a pawn that leaves or reaches a square: its rank among those of its file. In: X = square, plus 8 for Black.
; Keeps X; changes A, Y.
        .macro pawn_bits
        ldy FILE,x
        lda pawns,y
        eor RANK,x
        sta pawns,y
        .endm

; And the key of the pawns, by what is in key.
        .macro pawn_keys
        .irp k, 0,1,2,3
        lda pawn_key+\k
        eor key+\k
        sta pawn_key+\k
        .endr
        .endm
        .endif

moved_1:
        key_block PAWN
        cpy #0x10                       ; to the first or last rank?
        bcc 3f
        cpy #0x70
        bcs 3f                          ; and the carry is clear again
        .if CLASSIC
        sty pointer
        pawn_keys
        pawn_bits
        ldx pointer
        pawn_bits
        ldy pointer
        .endif
        bvs 2f
        stx kept
        ldx ply
        lda #0
        sta reversibles+1,x
        sta halfmoves+1,x
        ldx kept
        lda mv_from
        eor mv_to
        eor #0x20
        beq double_push
1:      row_page PAWN
        jmp quiet_finish
2:      row_page PAWN
        jmp capture_finish
3:      jmp promote

; Two squares: the enemy may capture en passant if he has a pawn beside this one, and if that
; is legal.
double_push:                            ; X = from, as kept
        ldx mv_to
        lda side
        eor #BLACK+PAWN
        cmp board+1,x
        beq 1f
        cmp board-1,x
        beq 1f
        ldx kept
        clc
        bcc 1b                          ; always
1:      ldx kept
        clc
        row_page PAWN
        jsr quiet_finish
        jmp set_ep

; The king's place, as move_legal wants it: Y keeps, and the carry is clear after it.
        .macro king_to square
        lda side
        bne black_\@
        lda #<JOINED_CENTRE+1
        clc
        sbc \square
        sta king_w
        bcs done_\@                     ; always, for no square is over 0x77
black_\@:
        lda #<JOINED_CENTRE+1
        clc
        sbc \square
        sta king_b
done_\@:
        clc
        .endm

moved_6:
        key_block KING
        bvs 1f
        king_to mv_to
        lda mv_from                     ; two files at once is castling: see king_safe
        eor mv_to
        and #3
        eor #2
        beq castle_rook
        stx kept
        ldx ply
        lda #KING_QUIET
        sta undo_cap_slot,x
        ldx kept
        row_page KING
        jmp quiet_finish
1:      king_to mv_to
        row_page KING
        jmp capture_finish

; The king has castled, but for his row; his hash keys are in key.
castle_rook:
        ldx ply
        lda #CASTLED
        sta undo_cap_slot,x
        ldy mv_to
        jsr rook_squares
        .if CLASSIC == 0
        tya                             ; 0 short, 2 long
        asl
        asl
        asl
        adc #<CASTLE_ROWS               ; they begin at a multiple of 64
        sta to_row
        ora #8
        ldx other_half                  ; the king's own side sees the files as they are
        cpx #8
        beq 2f
        ora #0x20
2:      sta to_row_2
        lda #>CASTLE_ROWS
        sta to_row+1
        sta to_row_2+1
        lda #<ZERO_ROW
        sta from_row
        sta from_row_2
        lda #>ZERO_ROW
        sta from_row+1
        sta from_row_2+1
        .endif
        lda side
        beq 1f
        iny
1:      .irp k, 0,1,2,3
        lda key+\k
        eor CASTLE_ROOK_KEY_\k,y
        sta key+\k
        .endr
        ldx rook_home
        ldy rook_castled
        jsr shift
        lda rook_castled
        pha
        jsr quiet_hash
        .if CLASSIC
        jsr castled_rook
        .endif
        pla
        sta mv_to
        rts                             ; the carry is still clear

; Where the rook of the king that castles to Y stands before and after.
; Out: Y = 0 for short, 2 for long castling. Keeps X.
rook_squares:
        tya
        and #4
        beq 1f
        iny
        sty rook_home
        dey
        dey
        sty rook_castled
        ldy #0
        rts
1:      iny
        sty rook_castled
        dey
        dey
        dey
        sty rook_home
        ldy #2
        rts

; ---- captures and quiet moves again, once the block of the piece is done ----

; The hash after a capture. X = ply, Y = the captured piece's place in its hash keys at pointer.
        .macro child_hash
        .irp k, 0,1,2,3
        lda key+\k
        eor #HASH_BLACK_\k
        eor now_hash+PAST*\k,x
        eor (pointer),y
        .if \k < 3
        iny
        .endif
        sta now_hash+PAST*\k+1,x
        .endr
        .endm

capture_finish:                         ; A = page of the rows, X = from, Y = to
        rows
        tya
        eor #BLACK
        tay
; Y = the captured piece's square, for its colour, kept = its type, carry clear.
; The half for its own side is the one of units 8 to 15.
captured:
        ldx kept
        lda KEY_LOW-1,x
        sta pointer
        lda KEY_PAGE-1,x
        sta pointer+1
        .if CLASSIC
        dex
        bne 1f
        tya
        tax
        jsr toggle_pawn
        txa
        tay
        jmp 2f
1:      tya
        and #BLACK
        tax
        lda officers
        sec
        sbc OFFICER,x
        sta officers
2:
        .else
        lda WEIGHT_PAGE-1,x
        adc ROW_PAGE,y
        sta cap_row+1
        sta cap_row_2+1
        lda ROW_LOW,y
        sta cap_row_2
        eor other_half
        sta cap_row
        .endif
        ldx ply
        child_hash
        lda castle
        beq 1f
        jsr castling_rights
1:      .if TT_KB
        next_place
        lda now_hash+2*PAST+1,x
        .if TT_KB == 12
        look_alike 2f
        jmp 3f
        .else
        cmp table_first,y
        beq 2f
        cmp table_second,y
        bne 3f
        .endif
2:      lda #WAITS_CAPTURE
        jmp wait
        .endif
3:      lda #0
        sta seen
        jmp update_capture

; By type: where its hash keys are, and the page of its rows.
KEY_LOW:
        .byte 0, 0x80, 0, 0x80, 0
KEY_PAGE:
        .irp t, 0,0,1,1,2
        .byte (HASH_KEYS+0x100*\t)@mos16hi
        .endr
        .if CLASSIC == 0
WEIGHT_PAGE:
        .irp t, 0,1,2,3,4
        .byte (WEIGHT_ROWS+0x400*\t)@mos16hi
        .endr
        .endif

; ---- castling rights ----

; Rights end when a move begins or ends on the first square of a king or rook. In: X = ply,
; castle not 0. Keeps X. The hash of ply + 1 is there already.
castling_rights:
        lda mv_from                     ; the usual case first: ranks 2 to 7
        clc
        adc #0x10
        and #0x60
        beq 3f
        lda mv_to
        adc #0x10
        and #0x60
        bne 1f
3:      lda mv_from
        jsr rights_lost
        sta kept
        lda mv_to
        jsr rights_lost
        ora kept
        and castle
        beq 1f
        ldy castle
        eor castle
        sta castle
        jsr 2f                          ; the old key out, the new one in
        ldy castle
2:      .irp k, 0,1,2,3
        lda now_hash+PAST*\k+1,x
        eor HASH_STATE_\k,y
        sta now_hash+PAST*\k+1,x
        .endr
1:      rts

rights_lost:
        tay
        and #0x70
        beq 1f
        eor #0x70
        bne 2f
        tya
        and #7
        ora #8
        tay
1:      lda CASTLE_LOST,y
        rts
2:      lda #0
        rts

CASTLE_LOST:                            ; by file, White's rank and Black's
        .byte 2,0,0,0,3,0,0,1, 8,0,0,0,12,0,0,4

; ---- en passant ----

; X = ply, A = ep.
make_with_ep:
        ldy #NONE
        sty ep
        cmp mv_to
        bne 1f
        ldy mv_from
        lda board,y
        and #7
        cmp #PAWN
        beq take_ep
1:      jsr make_go
        jsr key_out_ep
        clc
        rts

key_out_ep:                             ; the square that could be taken on is forgotten
        ldx ply
        lda undo_ep-1,x
key_ep:                                 ; A = the square, X = ply
        and #7
        ora #KEY_EP
        tay
key_state:                              ; Y = a place in HASH_STATE
        lda seen                        ; if make has looked for the hash before, that was too early
        bne 1f
        lda #0x80
        sta seen
1:
        .irp k, 0,1,2,3
        lda now_hash+PAST*\k,x
        eor HASH_STATE_\k,y
        sta now_hash+PAST*\k,x
        .endr
        rts

take_ep:
        lda mv_from
        sta undo_from,x
        lda mv_to
        sta undo_to,x
        eor #0x10
        sta kept                        ; the pawn that is taken
        tay
        jsr clocks_to_zero
        lda slots,y
        and #0x7F
        sta undo_cap_slot,x
        ora #0x80
        tax
        lda #NONE
        sta list_sq-0xA0,x
        ldx #0                          ; whose?
        lda side
        bne 1f
        inx
1:      dec others,x
        ldx kept
        empty_square
        ldx mv_from
        ldy mv_to
        jsr shift
        jsr clear_key
        lda mv_from
        ora side
        tax
        tay
        lda #PAWN
        jsr key_piece
        lda mv_to
        ora side
        tay
        lda #PAWN
        jsr key_piece
        .if CLASSIC
        jsr pawn_moves
        txa
        tay
        .endif
        clc
        row_page PAWN
        rows
        tya
        eor #0x10+BLACK
        tay
        lda #PAWN
        sta kept
        jsr captured
        .if CLASSIC
        jsr taken_ep
        .endif
        jsr key_out_ep
        sec
        rts

clocks_to_zero:                         ; X = ply
        lda #0
        sta reversibles+1,x
        sta halfmoves+1,x
        rts

clear_key:
        lda #0
        sta key
        sta key+1
        sta key+2
        sta key+3
        rts

; Adds the hash key of a piece to key. In: A = type, Y = square, plus 8 for Black. Keeps X, Y.
key_piece:
        sty pointer
        sec
        sbc #1
        lsr                             ; two types to a page
        bcc 1f
        pha
        tya
        ora #0x80
        sta pointer
        pla
        clc
1:      adc #>HASH_KEYS
        sta pointer+1
        tya
        pha
        ldy #0
2:      lda (pointer),y
        eor key,y
        sta key,y
        iny
        cpy #4
        bne 2b
        pla
        tay
        rts

        .if CLASSIC == 0
; The same as set_row for to_row or from_row in X, and the other half of the row for the one of
; to_row_2 and from_row_2 that belongs to it.
set_rows:
        jsr set_row
        eor other_half
        sta to_row_2-to_row,x
        lda 1,x
        sta to_row_2-to_row+1,x
        rts

; Writes the address of a row to the zero-page word X, as its own side sees the files. In: A = type,
; Y = square, plus 8 for Black. Out: A = its low byte. Keeps X, Y.
set_row:
        asl
        asl
        clc
        adc #>(WEIGHT_ROWS-0x400)
        adc ROW_PAGE,y
        sta 1,x
        lda ROW_LOW,y
        sta 0,x
        rts
        .endif

; After two squares by a pawn that stands beside an enemy pawn; that side is to move now. The
; square passed becomes ep only if a capture on it is legal, as move_legal relies on.
set_ep:
        lda mv_from
        sta pushed_from
        ldx mv_to
        stx pushed_to
        txa
        eor #0x10
        sta mv_to
        inx
        jsr try_ep
        bcs 1f
        ldx pushed_to
        dex
        jsr try_ep
        bcc 2f
1:      lda mv_to
        sta ep
        ldx ply
        jsr key_ep
2:      lda pushed_from
        sta mv_from
        lda pushed_to
        sta mv_to
        clc
        rts

try_ep:                                 ; the capture by a pawn on X, if there is one
        lda side
        ora #PAWN
        cmp board,x
        bne 1f
        stx mv_from
        jmp en_passant
1:      clc
        rts

; ---- promotion ----

; The pawn is on its last rank, on the board and in key. X = from, Y = to as for the rows.
promote:
        stx from_index
        sty to_index
        ldx #QUEEN                      ; two bits of mv_code: see position.h of the model
        lda mv_code
        bpl 1f
        dex
        dex
1:      and #0x08
        beq 2f
        dex
2:      stx kept
        .irp k, 0,1,2,3                 ; no pawn on that square
        lda key+\k
        eor HASH_KEYS+\k,y
        sta key+\k
        .endr
        .if CLASSIC
        pawn_keys                       ; the one that it leaves
        ldx from_index
        pawn_bits
        ldy to_index
        .endif
        lda kept
        jsr key_piece
        .if CLASSIC
        ldx side
        lda officers
        clc
        adc OFFICER,x
        sta officers
        .else
        lda kept
        ldx #to_row
        jsr set_rows
        .endif
        ldy mv_to
        lda kept
        ora side
        sta board,y
        ldx slots,y
        sta list_piece-0xA0,x
        .if CLASSIC == 0
        ldy from_index
        lda #PAWN
        ldx #from_row
        jsr set_rows
        .endif
        ldx ply
        jsr clocks_to_zero
        .if CLASSIC
        lda mv_to                       ; without the bits of the promotion until the sums are written
        sta undo_to,x
        .endif
        lda undo_cap_slot,x
        and #0x7F                       ; NO_SLOT becomes PROMOTED
        sta undo_cap_slot,x
        beq 3f
        ora #0x80
        tax
        lda list_piece-0xA0,x
        and #7
        sta kept
        lda to_index
        eor #BLACK
        tay
        clc
        jsr captured
        jmp 4f
3:      jsr quiet_hash
        .if CLASSIC
4:      ldx ply
        lda mv_code
        sta undo_to-1,x
        jmp promoted_pawn
        .else

; The update holds its low bytes for right whatever overflows, but takes it for granted that
; the weights of new and old square do so only in the WIDE_ units. For two kinds of piece there
; are some more, all of them from 8 on: here less 8. The side they belong to is to move by now.
4:      lda log_top
        cmp #DEEP
        beq 7f
        ldx #0
5:      ldy PROMOTION_UNITS,x
        bmi 7f
        lda (to_row_2),y
        sec
        sbc (from_row_2),y
        bvc 6f
        stx kept
        jsr event
        ldx kept
6:      inx
        bne 5b                          ; always
7:      clc
        rts
        .endif

; ---- unmake ----

; Takes back the move last made.
; In:  the position, ply > 0, as make left it.
; Out: the position before the move, evaluation included; not checker. Changes A, X, Y, V,
;      scratch.
unmake:
        dec ply
        ldx ply
        lda side
        eor #BLACK
        sta side
        lda undo_castle,x
        sta castle
        lda undo_ep,x
        sta ep
        .if CLASSIC == 0
        lda log_top
        bmi unmake_deep
log_full:
        cmp log_base,x
        bne unmake_events
        .endif
unmake_board:
        lda undo_from,x
        sta back
        ldy undo_to,x
        lda undo_cap_slot,x
        cmp #NO_SLOT
        bne not_quiet
unmake_quiet:                           ; A = NO_SLOT, Y = to
        ldx slots,y
        sta slots,y
        lda #0
        sta board,y
moved_back:                             ; the piece in slot X goes to its old square
        ldy back
        txa
        sta slots,y
        tya
        sta list_sq-0xA0,x
        lda list_piece-0xA0,x
        sta board,y
        .if CLASSIC
        and #7
        cmp #PAWN
        beq pawn_back
        .endif
        rts

        .if CLASSIC
; What the move of a pawn has changed is changed again. Out: A = PAWN, as moved_back leaves the type.
pawn_back:
        ldx ply
        lda undo_to,x
        ora side
        tay
        lda undo_from,x
        ora side
        tax
        jsr pawn_moves
        lda #PAWN
        rts

; In: X, Y = the squares of its move, plus 8 for Black. Out: X = the second. Changes A, Y, pointer.
pawn_moves:
        sty pointer
        jsr toggle_pawn
        ldx pointer
toggle_pawn:                            ; a pawn comes to square X or leaves it: keeps X
        .irp k, 0,1,2,3
        lda pawn_key+\k
        eor HASH_KEYS+\k,x
        sta pawn_key+\k
        .endr
        pawn_bits
        rts
        .endif

        .if CLASSIC == 0
unmake_events:
        jmp undo_events                 ; and on at unmake_board

unmake_deep:                            ; or the log is just rather full
        cmp #DEEP
        bne log_full
        jsr leave_deep
        jmp unmake_board
        .endif

not_quiet:
        bcc unmake_special
        cmp #KING_QUIET
        beq unmake_king
        sta taken
        ldx slots,y
        stx kept
        ldx taken
        jsr put_back
        ldx kept
        jsr moved_back
        and #7
        cmp #KING
        beq king_back
        rts

unmake_king:
        lda #NO_SLOT
        jsr unmake_quiet
king_back:
        king_to back
        .if CLASSIC
wing_back:
        ldx ply
        lda undo_from,x
        eor undo_to,x
        and #4
        beq 1f
        jmp set_turn
1:
        .endif
        rts

; A captured piece, by its slot X, on square Y again.
put_back:
        txa
        sta slots,y
        tya
        sta list_sq-0xA0,x
        lda list_piece-0xA0,x
        sta board,y
        cpx #BLACK_SLOT+0x80
        .if CLASSIC
        ldx #0
        bcs 1f
        inc others
        bne 2f                          ; always
1:      inc others+1
        ldx #BLACK
2:      and #7
        cmp #PAWN
        beq 3f
        lda officers
        clc
        adc OFFICER,x
        sta officers
        rts
3:      txa
        sty pointer
        ora pointer
        tax
        jmp toggle_pawn
        .else
        bcs 1f
        inc others
        rts
1:      inc others+1
        rts
        .endif

unmake_special:
        cmp #CASTLED
        beq unmake_castling
        sta taken
        tya                             ; without the bits of the promotion
        and #0x77
        sta kept
        tax
        ldy back
        jsr shift
        lda side
        ora #PAWN                       ; which it was
        sta board,y
        ldx slots,y
        sta list_piece-0xA0,x
        .if CLASSIC
        lda kept
        cmp #0x10
        bcc 3f
        cmp #0x70
        bcs 3f
        jsr pawn_back
        jmp 4f
3:      ldx side                        ; what it became is gone, the pawn is there again
        lda officers
        sec
        sbc OFFICER,x
        sta officers
        lda back
        ora side
        tax
        jsr toggle_pawn
4:
        .endif
        lda taken
        beq 2f                          ; PROMOTED
        ora #0x80
        tax
        lda kept
        and #0x70
        beq 1f
        eor #0x70
        beq 1f
        lda kept                        ; en passant
        eor #0x10
        sta kept
1:      ldy kept
        jmp put_back
2:      rts

unmake_castling:
        sty kept
        ldx kept
        ldy back
        jsr shift
        king_to back
        ldy kept
        jsr rook_squares
        ldx rook_castled
        ldy rook_home
        jsr shift
        .if CLASSIC
        jmp wing_back
        .else
        rts
        .endif

; ---- passing ----

; Passes the move. Earlier positions stop counting as repeats. In: ply < 32, the position.
; Out: the position with the other side to move, evaluation included. Not checker. Changes A,
;      X, Y, V, scratch.
make_null:
        ldx ply
        lda #0
        sta undo_from,x
        sta undo_to,x
        sta reversibles+1,x
        lda halfmoves,x
        sta halfmoves+1,x
        .irp k, 0,1,2,3
        lda now_hash+PAST*\k,x
        eor #HASH_BLACK_\k
        sta now_hash+PAST*\k+1,x
        .endr
        lda ep
        sta undo_ep,x
        jsr pass_views
        lda ep
        bmi 1f
        ldx ply
        jsr key_ep
        lda #NONE
        sta ep
1:      rts

; Takes back make_null. The same contract as unmake.
unmake_null:
        dec ply
        ldx ply
        lda side
        eor #BLACK
        sta side
        lda undo_ep,x
        sta ep
        .if CLASSIC == 0
        lda log_top
        cmp #DEEP
        bne 1f
        jmp leave_deep
1:
        .endif
        rts

; ---- between searches ----

; Plays a legal move of the game, which unmake cannot take back. Positions since the last capture
; or pawn move stay for is_repetition, up to GAME_PLIES.
; In:  as make, with ply 0.
; Out: as make, but the position is that of ply 0 and has no evaluation; fullmove is counted.
commit:
        jsr make
        php
        lda side
        bne 1f
        inc fullmove
        bne 1f
        inc fullmove+1
        bne 1f
        dec fullmove                    ; stops at 65535
        dec fullmove+1
1:      ldx #0
        stx ply
        lda halfmoves+1
        sta halfmoves
        lda reversibles+1
        cmp #GAME_PLIES+1
        bcc 2f
        lda #GAME_PLIES
2:      sta reversibles
        clc                             ; the entries that count, and the new one, one back
        eor #0xFF
        adc #GAME_PLIES+1
        tax
3:      .irp k, 0,1,2,3
        lda past_hash+PAST*\k+1,x
        sta past_hash+PAST*\k,x
        .endr
        inx
        cpx #GAME_PLIES+1
        bcc 3b
        plp
        rts

; Has the position on the board been there since the last capture, pawn move or pass?
; In: X = ply, A = its reversibles; past_hash. Out: carry set = yes. Changes A, Y, V, 1 byte of
; scratch. With less than 4 reversibles the answer is always no, and the search does not ask.
;
; Only every second position has the same side to move, and two plies cannot return. Four are
; compared in a pass; those too old are found out only when one seems to match.
;
; repeats_again goes on after a yes: was it there still earlier? In: X, Y and scratch as is_repetition
; left them. Out: as is_repetition.
is_repetition:
        eor #0xFF                       ; oldest = GAME_PLIES + ply - reversibles
        clc
        adc #GAME_PLIES+1
        clc
        adc ply
        sta oldest
        txa
        clc
        adc #GAME_PLIES-4
        tay
        bcc 3f                          ; always
2:      tya
        sec
        sbc #8
        bcc 5f
        tay
3:      cpy oldest
        bcc 5f
        lda now_hash,x
        cmp past_hash,y
        beq 4f
        cmp past_hash-2,y
        beq 8f
        cmp past_hash-4,y
        beq 7f
        cmp past_hash-6,y
        bne 2b
        dey
        dey
7:      dey
        dey
8:      dey
        dey
        cpy #0xF8                       ; below 0?
        bcs 7f
        cpy oldest
        bcc 5f
4:      .irp k, 1,2,3
        lda now_hash+PAST*\k,x
        cmp past_hash+PAST*\k,y
        bne 6f
        .endr
        sec
5:      rts
6:
repeats_again:                          ; on, two plies earlier
        dey
        dey
        cpy #0xFE
        bcc 3b
7:      clc
        rts

; The position reached looks like one in the table. If it is, a look there may end the node, so its
; accumulators wait: see seen. In: A = WAITS_QUIET or WAITS_CAPTURE, X = ply.
wait:
        .if CLASSIC == 0
        ldy log_top
        bmi update_now                  ; nothing waits where the position is deep
        .endif
        ldy undo_cap_slot,x
        bpl update_now                  ; promotion, castling, en passant
        sta seen
        .if CLASSIC == 0
        lda log_top
        sta log_base,x
        .endif
        next_ply

; Writes the accumulators of the position if they have waited. Changes A, X, Y, V, kept, and the
; state of the evaluation.
update_late:
        ldx seen
        dex
        cpx #WAITS_CAPTURE
        bcs 1f
        dec ply                         ; as they were when make left off
        lda side
        eor #BLACK
        sta side
        lda seen
        ldx ply
update_now:                             ; A, X as for wait
        lsr
        lda #0x80
        sta seen
        bcc 2f
        jmp position_end
2:      jmp update_capture
1:      rts

        .if TT_KB
quiet_waits:
        lda #WAITS_QUIET
        bne wait                        ; always
        .endif

; With rights left the key may change once more.
quiet_castling:
        ldx ply
        jsr castling_rights
        .if TT_KB
        next_place
        lda now_hash+2*PAST+1,x
        jmp quiet_look
        .else
        jmp quiet_new
        .endif

; Last in this file: it runs on into update_quiet, the first of the evaluation's file (link.ld checks that).
; A = page of the rows, X = from, Y = to as for the rows, carry clear.
quiet_finish:
        rows
quiet_hash:                             ; with the rows ready
        ldx ply
        .irp k, 1,0,3,2                 ; as child_hash, and on the way Y as next_place has it
        lda key+\k
        eor #HASH_BLACK_\k
        eor now_hash+PAST*\k,x
        sta now_hash+PAST*\k+1,x
        .if \k == 1 && TT_KB >= 4
        lsr
        .endif
        .if \k == 0 && TT_KB >= 4
        ror
        tay
        .endif
        .if \k == 0 && TT_KB == 2
        lsr
        tay
        .endif
        .endr
        ldx castle
        bne quiet_castling
        ldx ply
quiet_look:                             ; A = bits 16 to 23 of the hash
        .if TT_KB
        look_alike quiet_waits
        .endif
quiet_new:
        lda #0
        sta seen
position_end:
