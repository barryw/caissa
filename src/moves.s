; Move generation, in the order that moves.h of the model lays down.
;
; Both routines append pseudo-legal moves at end: the from byte at (end), the to byte, with
; the promotion bits, STORAGE_MOVES further on. They do not test for room.
;
; Captures are made at every second node and there are few of them, so all is built to find
; nothing fast. Whether an enemy stands on any of a pawn's, knight's or king's targets is one
; OR over the slots of those squares (see layout.inc); only if so are they looked at one by
; one. Rays are unrolled, 6 cycles for each empty square, and the square of a capture is found
; by walking the ray again. The code exists for each side, _w and _b, with the piece codes
; and the bit of an enemy's slot as constants; the rays, and what runs after a hit, serve both.
;
; Patched operands: the pages of the storage, put_from+2 and put_to+2, are written in each call
; before they are used, and capture_step+1 for each capture of a ray. last_rank_w+1 and
; last_rank_b+1 are another matter: see with_ep.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry.
;
; llvm-mc drops the sign in #<(-1), so the low byte is written #(-1)&0xFF.

        .include "layout.inc"

        .text
        .p2align 8                      ; link.ld checks that the hot loops cross no page
        .globl gen_captures, gen_quiets
        .globl put_last_ranks, capture_step, piece_w, loop_end_w, piece_b, loop_end_b

; ---- captures ----

        .set enemy, scratch             ; WHITE_SLOT or BLACK_SLOT, whichever the enemy has
        .set from, scratch+1
        .set target, scratch+2
        .set push, scratch+3

        .set LAST_W, 0x60               ; White's pawns from here up promote,
        .set LAST_B, 0x20               ;   Black's below here

; All of these keep Y, the slot, and X, the piece's square.

        .macro or_slots first, steps:vararg
        lda slots+\first,x
        .irp d, \steps
        ora slots+\d,x
        .endr
        .endm

; Off the own first rank there is nothing: go to \to if the code is for side \own = \side and
; the piece stands there. Costs 4 cycles or saves up to 17, and about half of them stand there.
        .macro skip_if_first own, side, to
        .if \own == \side
        .if \side
        cpx #0x70
        bcs \to
        .else
        cpx #0x10
        bcc \to
        .endif
        .endif
        .endm

; What ends a ray is own, enemy or edge (bit 7). With the side to move taken off, an enemy is 9
; to 14, and only for those 0x77 more overflows, whatever the carry. The seventh square may be
; empty and have no edge behind it that was looked at.
        .macro ray_captures way, step
        .irp n, 1,2,3,4,5,6
        lda board+\n*(\step),x
        bne 1f
        .endr
        lda board+7*(\step),x
        beq back_\way
1:      eor side
        adc #0x77
        bvs hit_\way
back_\way:
        .endm

; Apart, so that a ray without a capture takes no branch for it.
        .macro ray_hit way, step
hit_\way:
        lda #(-(\step))&0xFF
        jsr walk_to_capture
        jmp back_\way
        .endm

; To the next slot of the side to move.
        .macro rays_done
        lda side
        bne 1f
        jmp next_w
1:      jmp next_b
        .endm

        ray_hit right, 0x01
        ray_hit left, -0x01
; The captures of a bishop, rook or queen, for both sides; then on in the loop of its side.
ortho:
        ray_captures right, 0x01
        ray_captures left, -0x01
        cpx #0x70
        bcs back_up
        ray_captures up, 0x10
        cpx #0x10
        bcc back_down
        ray_captures down, -0x10
        lda list_piece,y
        lsr                             ; QUEEN is odd, ROOK even
        bcs diagonal
        rays_done
        ray_hit up, 0x10
        ray_hit down, -0x10
        ray_hit up_right, 0x11
        ray_hit up_left, 0x0F
diagonal:
        cpx #0x70
        bcs back_up_left
        ray_captures up_right, 0x11
        ray_captures up_left, 0x0F
        cpx #0x10
        bcc back_down_left
        ray_captures down_right, -0x0F
        ray_captures down_left, -0x11
        rays_done
        ray_hit down_right, -0x0F
        ray_hit down_left, -0x11

; The loop over the slots of a side. Y = slot in the lists, X = its square.
; \right and \left: a pawn's captures. From rank \last on, by \last_branch, it promotes; if
; not, the carry is \carry.
        .macro captures c, own, list, enemy_slot, right, left, last, last_branch, carry
next_\c:
        iny
        ldx list_sq,y
enter_\c:
        bmi dead_\c
piece_\c:
        lda list_piece,y
        cmp #PAWN+\own
        bne other_\c
last_rank_\c:
        cpx #\last
        \last_branch rare_\c
        or_slots \right, \left
        and #\enemy_slot
        bne pawn_takes_\c
        iny
        ldx list_sq,y
        bpl piece_\c
dead_\c:                                ; captured or unused; no test for the end is needed
        iny
        ldx list_sq,y
        bpl piece_\c
        iny
        ldx list_sq,y
        bmi dead_\c
        bpl piece_\c                   ; always
loop_end_\c:

other_\c:
        cmp #BISHOP+\own
        bcc small_\c
        beq 1f
        jmp ortho
1:      jmp diagonal

small_\c:                               ; a knight, or the 0 at the end of the list
        lsr
        beq done_\c
        skip_if_first \own, BLACK, 1f
        or_slots 0x21, 0x1F, 0x12, 0x0E
        and #\enemy_slot
        beq 1f
        sta enemy                       ; all that is left of it
        jsr knight_takes_up
1:      skip_if_first \own, 0, 1f
        or_slots -0x0E, -0x12, -0x1F, -0x21
        and #\enemy_slot
        beq 1f
        sta enemy
        jsr knight_takes_down
1:      iny
        ldx list_sq,y
        bpl piece_\c
        bmi dead_\c                    ; always
done_\c:
        rts

rare_\c:
        jsr rare_pawn
        jmp next_\c

pawn_takes_\c:                          ; put keeps the carry, and so does each sum
        lda slots+\right,x
        and #\enemy_slot
        beq 1f                          ; then it is the other one
        txa
        adc #(\right-\carry)&0xFF
        jsr put
        lda slots+\left,x
        and #\enemy_slot
        beq 2f
1:      txa
        adc #(\left-\carry)&0xFF
        jsr put
2:      jmp next_\c
        .endm

        captures w, 0, 0, BLACK_SLOT, 0x11, 0x0F, LAST_W, bcs, 0
        captures b, BLACK, BLACK_LIST, WHITE_SLOT, -0x0F, -0x11, LAST_B, bcc, 1

; The king, always the first in the list; then into the loop with the second slot.
        .macro king_captures c, list, enemy_slot
        ldx list_sq+\list
        .if \list
        or_slots 0x01, -0x01, -0x10, -0x11, -0x0F
        cpx #0x70                       ; as skip_if_first
        bcs 1f
        ora slots+0x10,x
        ora slots+0x11,x
        ora slots+0x0F,x
        .else
        or_slots 0x01, -0x01, 0x10, 0x11, 0x0F
        cpx #0x10
        bcc 1f
        ora slots-0x10,x
        ora slots-0x11,x
        ora slots-0x0F,x
        .endif
1:      ldy #\list+1
        and #\enemy_slot
        bne 3f
2:      ldx list_sq+\list+1
        jmp enter_\c
3:      sta enemy
        jsr king_takes
        jmp 2b
        .endm

; Appends all captures, en passant and promotions of the side to move.
; In:  end, side, ep, board, slots, lists.
; Out: end past the last move. Changes A, X, Y, C, V, N, Z, 4 bytes of scratch,
;      put_from+2, put_to+2, capture_step+1.
gen_captures:
        lda end+1
        sta put_from+2
        clc
        adc #>STORAGE_MOVES             ; storage_from begins a page, so the low bytes of
        sta put_to+2                    ;   the two addresses never change
        lda ep
        bpl with_ep
captures_go:
        lda side
        bne captures_b
        king_captures w, 0, BLACK_SLOT
captures_b:
        king_captures b, BLACK_LIST, WHITE_SLOT

; One generation in 500: every pawn goes to rare_pawn, which knows ep, as if it stood on its
; last rank but one. The operands are put back before this returns, so elsewhere they need not
; be written first; and rare_pawn makes the moves of any pawn, so with either value the moves
; are right.
with_ep:
        lda #0
        sta last_rank_w+1
        lda #0x80
        sta last_rank_b+1
        jsr captures_go
put_last_ranks:                         ; reset in game.s needs it too
        lda #LAST_W
        sta last_rank_w+1
        lda #LAST_B
        sta last_rank_b+1
        rts

; Some of these squares holds an enemy: which? In: X, enemy. Keeps X, Y.
        .macro each_enemy op, sign, carry, steps:vararg
        .irp d, \steps
        lda slots \sign \d,x
        and enemy
        beq 1f
        txa
        .ifnb \carry
        \carry
        .endif
        \op #(\d)&0xFF
        jsr put
1:
        .endr
        rts
        .endm

king_takes:
        each_enemy adc, +, clc, 0x01, -0x01, 0x10, -0x10, 0x11, 0x0F, -0x0F, -0x11
; To a square of the board, going up never sets the carry and going down never clears it.
knight_takes_up:
        clc
        each_enemy adc, +, , 0x21, 0x1F, 0x12, 0x0E
knight_takes_down:
        sec
        each_enemy sbc, -, , 0x0E, 0x12, 0x1F, 0x21

; The capture at the end of a ray, which is known to be there. In: X; A = what SBX subtracts for a
; step. A is 0 after each empty square. Keeps X, Y.
walk_to_capture:
        sta capture_step+1
        stx from
1:      lda #0xFF
capture_step:
        sbx #0                          ; X = (A and X) + step
        lda board,x
        beq 1b
        txa
        jmp put_known

; Appends a move. In: A = to byte; X = from square, or, for put_known, the variable from.
; Out: X = from square. Keeps Y and the carry.
put:    stx from
put_known:
        ldx end
put_to: sta storage_to,x                ; the page is patched
        lda from
put_from:
        sta storage_from,x              ; the page is patched
        tax
        inc end
        beq 1f
        rts
1:      inc end+1
        inc put_from+2
        inc put_to+2
        rts

; All captures and promotions of any pawn, for either side; for the few that promote or may
; take en passant. In: X = from. Keeps Y.
rare_pawn:
        stx from
        ldx #BLACK_SLOT
        lda side
        beq 1f
        ldx #WHITE_SLOT
        lda #0xE0                       ; 0x10 more is a step down
1:      stx enemy
        clc
        adc #0x10
        adc from                        ; with a carry for Black, but only the sum counts
        sta push
        tax
        inx
        jsr pawn_target
        ldx push
        dex
        jsr pawn_target
        ldx push
        lda board,x
        bne 2f
        txa
        jsr is_last_rank
        beq put_promotions
2:      rts

pawn_target:                            ; a capture on X, if there is one
        txa
        and #0x88
        bne 1f
        cpx ep
        beq 2f
        lda slots,x
        and enemy
        bne 2f
1:      rts
2:      txa
        jsr is_last_rank
        beq put_promotions
        lda target
        jmp put_known

is_last_rank:                           ; Z set if A is on the first or last; target = A
        sta target
        and #0x70
        beq 1f
        cmp #0x70
1:      rts

put_promotions:                         ; queen, rook, bishop, knight
        lda target
        jsr put_known
        lda target
        ora #0x08
        jsr put_known
        lda target
        ora #0x80
        jsr put_known
        lda target
        ora #0x88
        jmp put_known

; ---- quiet moves ----

; Here most squares give a move, so Y counts the moves and the slot is kept in memory.

        .set slot, scratch
        .set origin, scratch+1          ; the piece's square, while X walks
        .set to_ptr, scratch+2
        .set rights, scratch+4          ; castling, those of the side to move lowest

        .macro put_quiet                ; A = to byte, X = from square
        sta (to_ptr),y
        txa
        sta (end),y
        iny                             ; never 0 again: under 256 moves
        .endm

; Up, right: SBX needs A to have all bits of X, as it has after TXA.
        .macro quiet_ray step
        lda board+(\step),x
        bne 2f
        lda #0xFF
        sbx #(-(\step))&0xFF
1:      txa
        sta (to_ptr),y
        sbx #(-(\step))&0xFF
        lda origin
        sta (end),y
        iny
        lda board,x
        beq 1b
        ldx origin
2:
        .endm

; Down, left: X would wrap below square 0, where board,x reads no edge, so it goes only to
; empty squares.
        .macro quiet_ray_down step
        lda board+(\step),x
        bne 2f
1:      txa
        sbx #(-(\step))&0xFF
        txa
        sta (to_ptr),y
        lda origin
        sta (end),y
        iny
        lda board+(\step),x
        beq 1b
        ldx origin
2:
        .endm

; The loop over the slots, with the pawns. \up, \last, \carry as in captures; pushes to the last
; rank belong there. Beyond rank \home, by \home_branch, there is no double step; if there is,
; the carry is \carry again.
        .macro quiets c, own, up, last, last_branch, home, home_branch, carry
quiet_next_\c:
        ldx slot
1:      inx
        lda list_sq,x
        bmi 1b
        stx slot
        tax
        lda board,x                     ; the piece; bit 7 set for LIST_END
        cmp #PAWN+\own
        bne quiet_other
        lda board+\up,x
        bne quiet_next_\c
        cpx #\last
        \last_branch quiet_next_\c
        txa
        adc #(\up-\carry)&0xFF
        put_quiet
        cpx #\home
        \home_branch quiet_next_\c
        lda board+2*\up,x
        bne quiet_next_\c
        txa
        adc #(2*\up-\carry)&0xFF
        put_quiet
        bne quiet_next_\c               ; always
        .endm

quiet_knight:                           ; the carry as in knight_takes_up and _down
        clc
        .irp d, 0x21, 0x1F, 0x12, 0x0E
        lda board+\d,x
        bne 1f
        txa
        adc #\d
        put_quiet
1:
        .endr
        sec
        .irp d, 0x0E, 0x12, 0x1F, 0x21
        lda board-\d,x
        bne 1f
        txa
        sbc #\d
        put_quiet
1:
        .endr
        jmp quiet_exit

quiets_done:
        tya
        clc
        adc end
        sta end
        bcc 1f
        inc end+1
1:      rts

        quiets w, 0, 0x10, LAST_W, bcs, 0x20, bcs, 0

quiet_other:                            ; A = piece, X = square
        asl
        bcs quiets_done
        stx origin
        and #0x0F                       ; twice the type
        cmp #2*BISHOP
        beq 1f
        bcs quiet_ortho
        jmp quiet_knight
1:      jmp quiet_diagonal

quiet_exit:
        lda side
        beq quiet_next_w
        quiets b, BLACK, -0x10, LAST_B, bcc, 0x60, bcc, 1

quiet_ortho:
        quiet_ray 0x01
        quiet_ray_down -0x01
        quiet_ray 0x10
        quiet_ray_down -0x10
        lda board,x
        lsr                             ; QUEEN is odd, ROOK even
        bcs quiet_diagonal
        jmp quiet_exit
quiet_diagonal:
        quiet_ray 0x11
        quiet_ray 0x0F
        quiet_ray_down -0x0F
        quiet_ray_down -0x11
        jmp quiet_exit

; Appends all other pseudo-legal moves, castling included, even out of or through check.
; In:  end, side, castle, board, lists.
; Out: end past the last move. Changes A, X, Y, C, V, N, Z, 5 bytes of scratch.
gen_quiets:
        lda end
        clc
        adc #<STORAGE_MOVES
        sta to_ptr
        lda end+1
        adc #>STORAGE_MOVES
        sta to_ptr+1
        ldy #0
        lda castle
        ldx side
        beq 1f
        lsr
        lsr
        ldx #BLACK_LIST
1:      sta rights
        stx slot
        lda list_sq,x
        tax
        .irp d, 0x01, -0x01, 0x10, -0x10, 0x11, 0x0F, -0x0F, -0x11
        lda board+\d,x
        bne 1f
        txa
        clc
        adc #(\d)&0xFF
        put_quiet
1:
        .endr
        lsr rights                      ; short: a right means that king and rook are at home
        bcc 1f
        lda board+1,x
        ora board+2,x
        bne 1f
        txa
        adc #1                          ; and the carry
        put_quiet
1:      lsr rights                      ; long
        bcc 1f
        lda board-1,x
        ora board-2,x
        ora board-3,x
        bne 1f
        txa
        sbc #2
        put_quiet
1:      jmp quiet_exit
