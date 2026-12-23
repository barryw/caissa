; Timing kernel of the evaluation net8. Throwaway: only its cost is wanted.
;
; add, remove   X = 0x88 square, Y = piece code
; eval          score in A (low) and X (high)
;
; The accumulators hold what eval_net.c's do, split differently: low is a signed
; byte and high counts 256s, so sum = 256 * high + low. A signed 8-bit weight is
; then added with one ADC, and high changes only when that overflows.
;
; WEIGHT keeps its order. A row, 8 bytes, never crosses a page. run_timing writes
; tables.inc: V_k_u is OUTPUT[k][u], and T_n[a] = PRODUCT[127 + a + n] - PRODUCT[127 + a - n],
; which has the 11 values of n that the network needs in less room than PRODUCT and
; its two lookups would save.

        .include "tables.inc"

        .set lo, 2              ; 8 units as White sees the board, 8 as Black
        .set hi, 18
        .set stride, 8
        .set p0, 34             ; row for White's view
        .set p1, 36             ; and for Black's
        .set high, 38
        .set zp_end, 39
        .globl lo, stride, zp_end, add, remove, eval, side
        .irp u, 0,1,2,3,4,5,6,7
        .set hi_\u, hi+\u
        .globl hi_\u
        .endr

        .text

; ---- update ----

        .macro rows
        lda ROW_LOW,x
        sta p0
        eor #0xC0                ; the rank flipped
        sta p1
        lda PAGE_BLACK,y
        sec
        sbc ROW_HIGH,x
        sta p1+1
        lda PAGE_WHITE,y        ; one less: the carry is set
        adc ROW_HIGH,x
        sta p0+1
        ldy #0
        .endm

        .macro unit op, carry, view, u
        \carry
        lda lo+8*\view+\u
        \op (p\view),y
        sta lo+8*\view+\u
        bvs over_\op\()_\view\()_\u
back_\op\()_\view\()_\u:
        .endm

; Overflow to a negative low byte is a carry, to a positive one a borrow. V is
; still set, so BVS always branches.
        .macro over op, view, u
over_\op\()_\view\()_\u:
        bmi 1f
        dec hi+8*\view+\u
        bvs back_\op\()_\view\()_\u
1:      inc hi+8*\view+\u
        bvs back_\op\()_\view\()_\u
        .endm

        .macro update name, op, carry
        .irp u, 0,1,2,3
        over \op, 0, \u
        over \op, 1, \u
        .endr
\name:  rows
        .irp u, 0,1,2,3,4,5,6,7
        unit \op, \carry, 0, \u
        unit \op, \carry, 1, \u
        .iflt \u-7
        iny
        .endif
        .endr
        rts
        .irp u, 4,5,6,7
        over \op, 0, \u
        over \op, 1, \u
        .endr
        .endm

        update add, adc, clc
        update remove, sbc, sec

; ---- evaluation ----

; Adds the terms of one sign, those of output k for one view.
        .macro terms negative, view, k
        .irp u, 0,1,2,3,4,5,6,7
        .if NEGATIVE_\k\()_\u == \negative
        ldx hi+8*\view+\u
        beq 1f
        bmi 3f                  ; below 0: the term is 0
        ldx #127
        bne 2f
1:      ldx lo+8*\view+\u
        bmi 3f
2:
        .if \negative
        sbc T_\k\()_\u,x
        bcs 3f
        dec high
        sec
        .else
        adc T_\k\()_\u,x
        bcc 3f
        inc high
        clc
        .endif
3:
        .endif
        .endr
        .endm

; The carry stays clear while terms are added and set while they are subtracted.
        .macro output own, other
        lda #>OUTPUT_BIAS
        sta high
        lda #<OUTPUT_BIAS
        clc
        terms 0, \own, 0
        terms 0, \other, 1
        sec
        terms 1, \own, 0
        terms 1, \other, 1
        ldx high
        rts
        .endm

eval:   ldx side
        beq white
        jmp black
white:  output 0, 1
black:  output 1, 0

        .section .rodata
        weights
        products
        squares
        .section .position,"aw",@nobits
side:   .space 1
