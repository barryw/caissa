; The transposition table: find a position, read what is known of it, store it.
;
; It holds what the model's table holds: every position has two places, and the lowest bit of its
; hash tells which of them is its own. A place is a byte in each of 8 pages, at Y:
;
;       page 0  hash bits 16 to 23
;            1  hash bits 24 to 31
;            2  hash bits 8 to 15
;            3  bound in bits 6 and 7, search in bit 5, depth in bits 0 to 4; 0 = empty
;            4  move: from
;            5  move: to, with the bits of a promotion
;            6  score, low byte; a mate counts from this node, not from the root
;            7  score, high byte
;
; Y is the hash without its lowest bit: bits 1 to 8, or with 2 KB bits 1 to 7. The two places are
; at table_first and table_second. Four of five looks find nothing, so that is the shortest way:
; one byte of the hash compared with both places, and no pointer.
;
; Which place is looked at first is all the same. Only one of the two can hold a position, for
; table_store takes the one that does. Of a place that is empty only page 3 means anything, so
; to clear the table is to write 0 there.
;
; With 12 KB every position has three places, and most of the table is under the ROMs: see table_12k.inc.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"

        .text
        .globl table_find, table_read, table_store

        .set BOUND_PAGE, 0x300
        .set MOST_DEPTH, 31

        .if TT_KB == 0

table_find:
        clc
table_read:
table_store:
        rts

        .else

        .set found_score, value
        .set flip, scratch+4
        .set new, seen                  ; with bit 5 set: the position is not one that waits
        .set least, scratch+1

; No score lies between the evaluations, within 11,000, and the mates, from 29,900 on, where the
; model draws the line at 20,000: so a mate is one whose two highest bits are equal, as 0 is
; 0x8000. In: A = high byte of found_score. Branches if it is no mate. Changes A, C, V.
        .macro branch_if_no_mate target
        clc
        adc #0x40
        bmi \target
        .endm

; Moves a mate in found_score ply away from 0; table_read, which comes from above, toward 0.
; In: A = high byte.
        .macro away
        asl
        lda #0xFF
        adc #0
        sta flip                        ; 0 to add, 0xFF to subtract
        lda found_score
        eor flip
        clc
        adc ply
        eor flip
        sta found_score
        lda found_score+1
        eor flip
        adc #0
        eor flip
        sta found_score+1
1:      rts
        .endm

; What an entry is worth keeping for: 0 if empty, else more if it is of this search, then more the
; deeper it is. In: A = its byte in page 3, and Z for it. Out: A.
        .macro worth
        beq worth_\@
        eor other_search
        ora #0xC0
worth_\@:
        .endm

; Is the entry with the worth least worth more than the new one? Then leaves it.
        .macro leave_if_worth_more
        lda new
        ora #0xC0
        cmp least
        bcc 9f
        .endm

        .if TT_KB == 12
        .include "table_12k.inc"
        .else

; Points table_ptr at a page of the place that A stands for: A = which(place, page).
        .macro point page
        .if TT_KB == 4
        sta table_ptr+1
        lda #0
        sta table_ptr
        .else
        sta table_ptr
        lda #>(TT+\page)
        sta table_ptr+1
        .endif
        .endm

        .macro which place, page
        .if TT_KB == 4
        lda #>(\place+\page)
        .else
        lda #<\place
        .endif
        .endm

; Is the position on the board in the table?
; In:  ply, now_hash. Out: carry set = yes; then A = its byte in page 3, table_ptr = that page, for
;      table_read. In either case X = ply, and Y as above; but with TT_KB = 0 the answer is always
;      no, and X and Y stay as they were.
table_find:
        ldx ply
        .if TT_KB == 4
        lda now_hash+PAST,x
        lsr
        lda now_hash,x
        ror
        .else
        lda now_hash,x
        lsr
        .endif
        tay
        lda now_hash+2*PAST,x
        cmp table_first,y
        beq find_first
find_other:
        cmp table_second,y
        beq find_second
        clc
        rts
find_first:
        which table_first, 0x100
        jsr find_rest
        bcs 1f
        lda now_hash+2*PAST,x
        bcc find_other                  ; always
find_second:
        which table_second, 0x100
find_rest:
        point 0x100
        lda now_hash+3*PAST,x
        cmp (table_ptr),y
        bne 2f
        inc table_ptr+1
        lda now_hash+PAST,x
        cmp (table_ptr),y
        bne 2f
        inc table_ptr+1
        lda (table_ptr),y
        beq 2f                          ; empty; else the carry is still set
1:      rts
2:      clc
        rts

; What the table has of the position just found.
; In:  Y, table_ptr as table_find left them; ply. Out: mv_from, mv_code, mv_to; found_score, a mate
;      counted from the root. Changes A, C, V, table_ptr, 1 byte of scratch.
table_read:
        inc table_ptr+1
        lda (table_ptr),y
        sta mv_from
        inc table_ptr+1
        lda (table_ptr),y
        sta mv_code
        and #0x77
        sta mv_to
        inc table_ptr+1
        lda (table_ptr),y
        sta found_score
        inc table_ptr+1
        lda (table_ptr),y
        sta found_score+1
        branch_if_no_mate 1f
        lda found_score+1
        eor #0x80

mate_away:
        away

; Writes the new entry and returns.
        .macro write place
        .irp k, 2,3,1
        lda now_hash+\k*PAST,x
        sta \place+0x100*((\k+1)%3),y
        .endr
        lda new
        eor other_search                ; bit 5 is now that of this search
        sta \place+BOUND_PAGE,y
        lda node_move_from,x
        sta \place+0x400,y
        lda node_move_to,x
        sta \place+0x500,y
        lda found_score
        sta \place+0x600,y
        lda found_score+1
        sta \place+0x700,y
9:      rts
        .endm

; Stores the node at ply, unless what it would replace is worth more. That is the entry of the
; position, or else the one of its two places that is worth less, of equals its own place. An entry
; of this search that is deeper gives way neither to the same position nor to quiescence.
; In:  A = bound, with bit 5 set: 0x60 upper, 0xA0 lower, 0xE0 exact; ply, now_hash, other_search;
;      at ply node_best, node_move and node_depth.
; Out: the table; X = ply. Changes A, Y, V, table_ptr, found_score, 5 bytes of scratch.
table_store:
        sta new
        ldx ply
        lda node_depth,x
        cmp #MOST_DEPTH
        bcc 1f
        lda #MOST_DEPTH
1:      ora new
        sta new                         ; but for bit 5, which must still tell the search
        lda node_best_low,x
        sta found_score
        lda node_best_high,x
        sta found_score+1
        branch_if_no_mate 1f
        lda found_score+1
        jsr mate_away
1:      jsr table_find
        bcs store_same
        lda table_first+BOUND_PAGE,y
        worth
        sta least
        lda table_second+BOUND_PAGE,y
        worth
        cmp least
        bcc 2f
        bne store_first
        lda now_hash,x
        lsr
        bcc store_first
        lda least
2:      sta least
        lda node_depth,x
        bne store_second
        leave_if_worth_more
store_second:
        write table_second
store_same:
        worth
        sta least
        leave_if_worth_more
        .if TT_KB == 4
        lda table_ptr+1
        cmp #>table_second
        .else
        lda table_ptr
        cmp #<table_second
        .endif
        bcs store_second
        bcc 5f                          ; always
store_first:
        lda node_depth,x
        bne 5f
        leave_if_worth_more
5:      write table_first
        .endif
        .endif
