; Timing kernel of the evaluation net16. Throwaway: only its cost is wanted.
;
; add, remove   X = 0x88 square, Y = piece code
; eval          score in A (low) and X (high)
;
; As net8.s, but 2 KB of code and 48 bytes of zero page do not hold 32 units
; unrolled the same way. So the units that seldom overflow correct their high byte
; in a subroutine, the high bytes of only 5 units per view are in zero page, evaluation has one
; copy for both sides to move, and the products come from PRODUCT itself.

        .include "tables.inc"

; Each view has 21 bytes of zero page: 16 low bytes and 5 high bytes. The other
; high bytes are as far apart, so that one index serves all.
        .set stride, 21
        .set lo, 2
        .set hi_0, 18           ; the units that overflow most often
        .set hi_4, 19
        .set hi_9, 20
        .set hi_12, 21
        .set hi_14, 22
        .set p0, 44             ; row for White's view
        .set p1, 46             ; and for Black's
        .set high, 48
        .set zp_end, 49
        .irp u, 1,2,3,5,6,7,8,10,11,13,15
        .set hi_\u, hi+\u
        .endr
        .irp u, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        .globl hi_\u
        .endr
        .globl lo, stride, zp_end, add, remove, eval, side

        .text

; ---- update ----

        .macro rows
        lda ROW_LOW,x
        sta p0
        eor #0x80                ; the rank flipped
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

; Overflow to a negative low byte is a carry, to a positive one a borrow.
        .macro short op, carry, view, u
        \carry
        lda lo+stride*\view+\u
        \op (p\view),y
        sta lo+stride*\view+\u
        bvc 1f
        jsr over\view
1:
        .endm

        .macro fast op, carry, view, u
        \carry
        lda lo+stride*\view+\u
        \op (p\view),y
        sta lo+stride*\view+\u
        bvc 2f
        bmi 1f
        dec hi_\u+stride*\view
        bvs 2f                  ; always
1:      inc hi_\u+stride*\view
2:
        .endm

        .macro both kind, op, carry, u
        \kind \op, \carry, 0, \u
        \kind \op, \carry, 1, \u
        .iflt \u-15
        iny
        .endif
        .endm

        .macro update name, op, carry
\name:  rows
        both fast, \op, \carry, 0
        both short, \op, \carry, 1
        both short, \op, \carry, 2
        both short, \op, \carry, 3
        both fast, \op, \carry, 4
        both fast, \op, \carry, 5
        both short, \op, \carry, 6
        both short, \op, \carry, 7
        both short, \op, \carry, 8
        both fast, \op, \carry, 9
        both fast, \op, \carry, 10
        both short, \op, \carry, 11
        both fast, \op, \carry, 12
        both short, \op, \carry, 13
        both fast, \op, \carry, 14
        both short, \op, \carry, 15
        rts
        .endm

        .macro correct view
over\view:
        bmi 1f
        tya
        tax
        dec hi+stride*\view,x
        rts
1:      tya
        tax
        inc hi+stride*\view,x
        rts
        .endm

        update add, adc, clc
        update remove, sbc, sec
        correct 0
        correct 1

; ---- evaluation ----

; Adds PRODUCT[127 + a + v] and subtracts PRODUCT[127 + a - v]. The carry is set
; before and after: ADC adds one too many, and SBC, with the carry clear, takes it
; away again. Y chooses the view. The first two terms, both positive, cannot carry:
; bias, terms and PRODUCT[127 + a + v] come to less than 256.
        .macro term k, u, first
        ldx hi_\u,y
        beq 1f
        bmi 5f                  ; below 0: the term is 0
        ldx #127
        bne 2f
1:      ldx lo+\u,y
        bmi 5f
2:      adc PRODUCT+127+V_\k\()_\u,x
        .ifb \first
        bcc 4f
        inc high
        clc
        .endif
4:      sbc PRODUCT+127-V_\k\()_\u,x
        .ifb \first
        bcs 5f
        dec high
        sec
        .endif
5:
        .endm

eval:   ldx side
        ldy OWN,x
        lda #>OUTPUT_BIAS
        sta high
        lda #<OUTPUT_BIAS
        sec
        term 0, 0, first
        term 0, 1, first
        .irp u, 2,3,4,5,6,7,8,9,10,11,12,13,14,15
        term 0, \u
        .endr
        ldx side
        ldy OTHER,x
        .irp u, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        term 1, \u
        .endr
        ldx high
        rts

        .section .rodata
        weights
        products
        squares
OWN:    .byte 0
OTHER:  .byte stride, 0

        .section .work,"aw",@nobits
hi:     .space 16
        .space 5
        .space 16
        .section .position,"aw",@nobits
side:   .space 1
