; Attacks, legality and check.
;
; All of it hangs on JOINED, indexed by the way between two squares: does anything join them,
; along which direction, and which pieces attack that way. (king_w),y and (king_b),y read it
; for the way from a king to square Y. Most answers need nothing more. Lines are walked by
; unrolled rays, 6 cycles for each empty square; the edge ends them by itself.
;
; What depends on the side to move exists twice, _w and _b, so that addresses and piece codes
; are constants.
;
; Patched operands, each written on every pass before it is used: the low byte of JMP (RAYS),
; the vector of a ray, at legal_jump_w, legal_jump_b, check_jump_w and check_jump_b; and the
; step that SBX subtracts, at walk_step.
;
; No routine changes I or D, and D must be clear. Registers and flags not named under In may
; hold anything.

        .include "layout.inc"

        .text
        .p2align 8                      ; link.ld checks that the hot parts cross no page
        .globl square_attacked, move_legal, in_check_after, in_check
        .globl legality_end, check_end, en_passant
        .globl ray_right, ray_left, ray_up, ray_down
        .globl ray_up_right, ray_down_left, ray_up_left, ray_down_right

; ---- square_attacked ----

; Does a side attack a square? Whatever stands on it is ignored.
; In:  X square, A attacking side (0 White, 8 Black).
; Out: carry set = yes, Y = the square. Changes A, X, V, no memory.
;
; by_white and by_black, the scans, also serve kings that step: V tells who asks, since
; nothing in them changes it. They take the square in Y. With V set, an unattacked one goes on
; to king_safe, and an attacked one is a move that is not legal: carry clear.

        .macro attacked                 ; the end of a scan that found an attacker
        sec
        bvc 9f
        clc
9:      rts
        .endm

; Each line in one pass: a king that far away is taken for an attacker first, and looked at
; again. LAX leaves the piece in both A and X.
        .macro line_end step, black     ; 1: attacked, or a king to look at. 5: nothing
        cpx #KING+\black
        bne 1f
        lda board+(\step),y             ; next to the square?
        beq 5f
1:      attacked
5:
        .endm

        .macro line_walk step, first
        .irp n, 1,2,3,4,5,6
        .if \n >= \first
        lax board+\n*(\step),y
        bne 4f
        .endif
        .endr
        lax board+7*(\step),y           ; still 0 if there is no edge until after this one
4:      bmi 5f                          ; the edge
        .endm

; Codes 4 to 7 (7 does not exist) are what remains of a piece without its low two bits.
        .macro ortho_scan step, black
        line_walk \step, 1
        alr #0xFC
        cmp #(ROOK+\black)/2
        bne 5f
        line_end \step, \black
        .endm

        .macro diagonal_scan step, black
        line_walk \step, 1
        lda DIAGONAL_OR_KING,x
        attacker_else 5f, \black
        line_end \step, \black
        .endm

; The two diagonals that pawns attack along.
        .macro pawn_scan step, black
        lax board+(\step),y
        beq 2f
        bmi 5f
        lda DIAGONAL_NEXT,x
        attacker_else 5f, \black
1:      attacked
2:      line_walk \step, 2
        lda FAR_DIAGONAL,x
        .if \black
        bmi 1b
        .else
        beq 1b
        .endif
5:
        .endm

        .macro attacker_else no, black
        .if \black
        bpl \no
        .else
        bne \no
        .endif
        .endm

; The likeliest attackers first, as counted in searches, and the knights last.
        .macro scan black, back
        pawn_scan \back*0x0F, \black
        pawn_scan \back*0x11, \black
        ortho_scan -0x01, \black
        ortho_scan \back*0x10, \black
        ortho_scan -\back*0x10, \black
        ortho_scan 0x01, \black
        diagonal_scan -\back*0x0F, \black
        diagonal_scan -\back*0x11, \black
        lda #KNIGHT+\black
        .irp jump, 0x21,0x1F,0x12,0x0E,-0x0E,-0x12,-0x1F,-0x21
        cmp board+(\jump),y
        beq 1f
        .endr
        bvs 3f
        clc
        rts
1:      attacked
3:      lda castle                      ; the king is safe there, and may go if this is no
        bne 4f                          ; castling
        sec
        rts
4:      jmp king_safe
        .endm

square_attacked:
        clv
        cmp #BLACK
        txa
        tay
        bcc by_white
        jmp by_black
by_white:
        scan 0, -1
by_black:
        scan BLACK, 1

; ---- move_legal ----

; Is a pseudo-legal move legal?
; In:  mv_from, mv_to; side, castle, ep, checker (NONE unless in check), king_w, king_b, board,
;      lists.
; Out: carry set = yes. Board as before. Changes A, X, Y, V, scratch, legal_jump_*, walk_step.
;
; An en passant capture empties two squares, but out of check it needs no test of its own.
; ep is set only while some capture on it is legal; make and position setup must never set it
; without testing that. Then:
;  - the capturer's own line is the ordinary pin test;
;  - on the captured pawn's file the capturer lands on the line and blocks it;
;  - a diagonal through the captured pawn opens for both capturers alike, so neither capture
;    would be legal and ep not set;
;  - on the rank a single capturer would open the line and ep not be set, and of two the one
;    that stays blocks it.

        .macro legality c, king, own, enemy_scan
legal_\c:
        lda checker
        bpl evade_\c
; Nothing left to fear but a pin, and that needs a line with the king.
unpinned_\c:
        ldy mv_from
        lda (\king),y
        bmi on_line_\c
        sec
        rts
on_line_\c:
        cmp #ON_LINE                    ; sets the carry: "legal", which the rays keep
        beq steps_\c
        sta legal_jump_\c+1
legal_jump_\c:
        jmp (RAYS)                      ; beyond the piece, an enemy slider? ends in rts or slider

; The king steps. Its own square on a line needs no thought when it is not in check: what
; comes along that line would be giving check.
steps_\c:
        sbc #1                          ; 0x80 - 1 overflows: V set for the scan
        ldy mv_to
        jmp \enemy_scan

evade_\c:                               ; in check
        ldx ep
        bpl passing_\c
not_passing_\c:
        ldy mv_to
        lda (\king),y
        bmi reach_\c
        lsr                             ; 0 or KNIGHT_JUMP goes to the carry
        bcs 1f
        rts
1:      cpy checker                     ; off the king's lines only a knight can be taken
        beq unpinned_\c
        clc
        rts

; To a square on a line of the king: a step of the king, or capturing the checker, or
; stepping between.
reach_\c:
        ldx mv_from
        cpx list_sq+\own/8*BLACK_LIST
        beq king_out_\c
        cpy checker                     ; the carry, mv_to >= checker, is used below
        beq unpinned_\c
        ldy checker                     ; the king's own square, for two checkers, has no line
        eor (\king),y
        and #THE_LINE
        bne 3f
        lda (\king),y                   ; the same line: is it nearer?
        and #STEP_BACK
        beq 2f
        bcs unpinned_\c
        rts
2:      bcc unpinned_\c
3:      clc
        rts
        .endm

; The rest of it, apart so that the branches above reach.
        .macro legality_rare c, own, enemy_scan
; The king leaves check: it must not hide the squares behind it, so it leaves the board.
king_out_\c:
        lda #0
        sta board,x                     ; Y = mv_to
        clv
        jsr \enemy_scan
        ldx mv_from
        lda #KING+\own
        sta board,x
        bcs 1f
        lda castle
        bne 2f
        sec
        rts
1:      clc
        rts
2:      jmp not_castling

passing_\c:                             ; X = ep, which is set; is this the capture?
        cpx mv_to
        bne 4f
        ldx mv_from
        lda board,x
        cmp #PAWN+\own
        bne 4f
        jmp en_passant
4:      jmp not_passing_\c
        .endm

        legality_rare w, 0, by_black
move_legal:
        lda side
        bne legal_b
        legality w, king_w, 0, by_black
        legality b, king_b, BLACK, by_white
legality_end:
        legality_rare b, BLACK, by_white

; A king not in check steps to a square that is not attacked. Two files at once is castling:
; the files then differ in bit 1 and not in bit 0, as no single step has it.
king_safe:
        lda mv_to
        eor mv_from
        and #3
        cmp #2                          ; the carry is set for 2 and 3
        beq castling
        sec
        rts
castling:                               ; the square crossed; the carry is set, the sum even
        lda mv_from
        adc mv_to
        lsr
        tax
        lda side
        eor #BLACK
        jsr square_attacked
        bcs no
        sec
        rts

; Out of check no castling is legal.
not_castling:
        lda mv_to
        eor mv_from
        and #3
        cmp #2
        beq no
        sec
        rts
no:     clc
        rts

; In check: takes the pawn on the board, looks at everything, and puts it back. Rare, so for
; both sides.
; X = mv_from, A = the capturing pawn.
en_passant:
        sta scratch
        ldy #0
        jsr put_pawns
        ldx list_sq
        lda side
        beq 1f
        ldx list_sq+BLACK_LIST
1:      eor #BLACK
        jsr square_attacked
        ldy scratch
        jsr put_pawns                   ; keeps the carry
        bcs no
        sec
        rts
; Y = 0 makes the capture and Y = the pawn takes it back; the carry is kept.
put_pawns:
        ldx mv_from
        tya
        sta board,x
        eor scratch
        ldx mv_to
        sta board,x
        txa
        eor #0x10
        tax
        tya
        beq 1f
        eor #BLACK
1:      sta board,x
        rts

; ---- in_check_after ----

; Is the side to move in check, after the other side made a legal move? Only the piece that
; moved can attack the king, and pieces behind the square it left.
; In:  mv_from, mv_to as make leaves them; side, king_w, king_b, board and lists after
;      the move.
;      After castling mv_to must be the rook's new square: the king that moved cannot give
;      check, and nothing lies behind its old square. After an en passant capture make calls
;      in_check instead, since two squares were left.
; Out: carry set = yes, A = what checker must be. When clear, checker must be NONE.
;      Changes A, X, Y, scratch, V, check_jump_*, walk_step.

        .macro check_after c, king, own
after_\c:
        ldy mv_to
        lda (\king),y
        bne joined_\c
left_\c:
        ldy mv_from
        lda (\king),y
        clc                             ; "no check", which the rays keep
        bmi 1f
        rts
1:      sta check_jump_\c+1
check_jump_\c:
        jmp (RAYS)

joined_\c:
        ldx board,y
        and ATTACKS,x
        beq left_\c
        cmp #DIAGONAL
        bcc 3f                          ; a pawn or a knight
        lda (\king),y
        jsr walk_toward
        bne left_\c                     ; something stands between
3:      jsr left_\c                     ; also from behind?
        bcc 4f
        cmp mv_to                       ; a pawn that promoted may be that piece itself
        beq 5f
        lda list_sq+\own/8*BLACK_LIST    ; two
        sec
        rts
4:      lda mv_to
        sec
5:      rts
        .endm

in_check_after:
        lda side
        bne after_b
        check_after w, king_w, 0
        check_after b, king_b, BLACK

; Goes from Y against the direction A (from JOINED) to the first piece: toward the king that
; the direction starts from.
; Out: Z set if that is the king of the side to move, X its square. Changes A, Y, carry.
walk_toward:
        tax
        lda TOWARD-0xA0,x
        sta walk_step+1
        tya
        tax
        lda #0xFF
walk_step:
        sbx #0                          ; X = (A and X) - step
        ldy board,x
        beq walk_step
        tya
        eor side
        cmp #KING
check_end:
        rts

; ---- rays ----

; What is the first piece from Y on, for a Y with a king on the other side? Reached by JMP
; (RAYS) with the low byte from JOINED.
; In:  Y square, side.
; Out: rts, or slider for an enemy piece that moves along the line, both with Y and the carry
;      as before; the carry is the answer if there is no such piece. Changes A, X.
        .macro ray name, step, seen
ray_\name:
        .irp n, 1,2,3,4,5
        ldx board+\n*(\step),y
        bne 1f
        .endr
        ldx board+6*(\step),y           ; the last: the king is on the other side of Y
1:      bmi 2f                          ; the edge
        lda \seen,x
        eor side
        beq 3f
2:      rts
3:      jmp slider
        .endm

        .p2align 8                      ; four to a page: no branch crosses one
        ray right, 0x01, SEEN_ORTHO
        ray left, -0x01, SEEN_ORTHO
        ray up, 0x10, SEEN_ORTHO
        ray down, -0x10, SEEN_ORTHO

; An enemy slider looks at Y = mv_from from behind. If only the king is on the other side,
; the piece there is pinned (carry set, from move_legal) or its leaving gave check (clear).
slider: jsr from_king
        bcc 1f
        ldy mv_to                       ; along the line a pinned piece may move
        sta scratch
        jsr from_king
        eor scratch
        and #THE_LINE
        beq 2f                          ; the carry is still set: legal
        lda scratch
        ldy mv_from
        jsr walk_toward
        beq 3f
        sec
2:      rts
1:      sta scratch
        jsr walk_toward
        bne 3f
        lda scratch                     ; check: find the slider
        eor #STEP_BACK
        ldy mv_from
        jsr walk_toward
        txa
        sec
        rts
3:      clc
        rts

; JOINED for the way from the king of the side to move to Y. Changes only A.
from_king:
        lda side
        bne 1f
        lda (king_w),y
        rts
1:      lda (king_b),y
        rts

        .p2align 8
        ray up_right, 0x11, SEEN_DIAGONAL
        ray down_left, -0x11, SEEN_DIAGONAL
        ray up_left, 0x0F, SEEN_DIAGONAL
        ray down_right, -0x0F, SEEN_DIAGONAL

; ---- in_check ----

; Is the side to move in check, in any position? Looks at every enemy piece. For the root and
; after en passant; in_check_after is the fast one.
; In:  side, king_w, king_b, board, lists.
; Out: carry set = yes, A = what checker must be: NONE when clear. Changes X, Y, V, scratch,
;      walk_step.
in_check:
        lda #NONE
        sta scratch+1
        ldx #0                          ; the enemy's first slot
        lda side
        bne 7f
        ldx #BLACK_LIST
7:      stx scratch
        txa
        clc
        adc #15
        tax
1:      stx scratch+2
        ldy list_sq,x
        bmi 3f                          ; captured or unused
        lda list_piece,x
        tax
        jsr from_king
        and ATTACKS,x
        beq 3f
        cmp #DIAGONAL
        bcc 2f
        sty scratch+3
        jsr from_king
        jsr walk_toward
        bne 3f
        ldy scratch+3
2:      bit scratch+1
        bpl 4f                          ; the second
        sty scratch+1
3:      ldx scratch+2
        dex
        bmi 5f
        cpx scratch
        bcs 1b
5:      lda scratch+1
        cmp #NONE                       ; set only for NONE
        beq 6f
        sec
        rts
6:      clc
        rts
4:      ldx list_sq
        lda side
        beq 7f
        ldx list_sq+BLACK_LIST
7:      txa
        sec
        rts
