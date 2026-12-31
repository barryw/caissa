; The transposition table of 12 KB, for a host that gives the engine nearly all of a C64. table.s includes it with TT_KB=12.
;
; A position has three places. Bits 1 to 8 of its hash are Y, and bit 0 tells which three of the six bytes at Y in each plane
; are its own; of places that are worth the same, bit 9 names the one that goes. A plane is six pages, one for each place:
;
;       $C000   hash bits 16 to 23                  always there: all that a look reads if it finds nothing,
;       $C600   bound, search, depth; 0 = empty     and that a store reads to choose
;       $CC00   hash bits 24 to 31                  from $D000 on under the I/O
;       $D200   hash bits 8 to 15
;       $D800   move: from
;       $DE00   move: to                            two pages; the other four from $F000 on, under the KERNAL
;       $F400   score, low byte
;       $FA00   score, high byte
;
; What is behind I/O and ROM is read and written with interrupts off and $01 = $34, for some 100 cycles; then $01 is $36 again,
; which is what the host must have there. The table goes to the last byte: the place of the NMI vector is an entry like the
; others. So the host has to see to it that no NMI comes: see examples/tournament/tournament.c.

        .set HOLE, 0xE0                 ; its page; it ends at $F000

        .macro open
        php
        sei
        lda #0x34
        sta 0x01
        .endm

; Changes A; the flags are those before open.
        .macro close
        lda #0x36
        sta 0x01
        plp
        .endm

; table_ptr to the same place, planes further on; on_over_hole is for the two steps that may meet the hole. Changes A, C, V.
        .macro on planes
        lda table_ptr+1
        clc
        adc #6*\planes
        sta table_ptr+1
        .endm
        .macro on_over_hole
        lda table_ptr+1
        clc
        adc #6
        cmp #HOLE
        bcc 7f
        cmp #HOLE+0x10
        bcs 7f
        adc #0x10
7:      sta table_ptr+1
        .endm

; A = the first page of the plane that the position has at Y. In: X = ply. Changes C.
        .macro first_of plane
        lda now_hash,x
        lsr
        lda #>\plane
        bcc 7f
        adc #2                          ; and the carry
7:
        .endm

; As in table.s.
table_find:
        ldx ply
        lda now_hash+PAST,x
        lsr
        lda now_hash,x
        ror
        tay
        lda now_hash+2*PAST,x
        look_alike find_out
        clc
        rts

; One of the three looks like it. Few do that are not, so this takes them one by one.
find_out:
        lda #0
        sta table_ptr
        first_of table_first
1:      sta table_ptr+1
        lda now_hash+2*PAST,x
        cmp (table_ptr),y
        bne find_next
        on 1
        lda (table_ptr),y
        beq find_back_1                 ; empty
        on 1
        open
        lda (table_ptr),y
        cmp now_hash+3*PAST,x
        bne find_back_2
        on 1
        lda (table_ptr),y
        cmp now_hash+PAST,x
        bne find_back_3
        close
        lda table_ptr+1
        sec
        sbc #12
        sta table_ptr+1
        lda (table_ptr),y
        rts                             ; the carry is set
find_back_3:
        jsr find_back
find_back_2:
        close
        jsr find_back
find_back_1:
        jsr find_back
find_next:
        ldx table_ptr+1
        inx
        txa
        ldx ply
        cmp #>(table_first+0x300)
        beq 2f
        cmp #>(table_first+0x600)
        bne 1b
2:      clc
        rts
find_back:
        lda table_ptr+1
        sec
        sbc #6
        sta table_ptr+1
        rts

; Stores the node at ply, as table.s says of it.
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

; None of the three has it. The one worth least, of equals its own, then the first.
        .set chosen, scratch            ; a page of table_bounds
        .set left, scratch+2
        lda #0
        sta table_ptr
        first_of table_bounds
        sta table_ptr+1
        sta left
        lda now_hash+PAST,x
        and #2                          ; bit 9
        beq 1f
        inc table_ptr+1
1:      lda (table_ptr),y
        worth
        sta least
        lda table_ptr+1
        sta chosen
        lda left
        sta table_ptr+1
        lda #3
        sta left
2:      lda (table_ptr),y
        worth
        cmp least
        bcs 3f
        sta least
        lda table_ptr+1
        sta chosen
3:      inc table_ptr+1
        dec left
        bne 2b
        lda chosen
        sta table_ptr+1
        lda node_depth,x
        bne store_there
        beq store_unless                ; always

store_same:
        worth
        sta least
store_unless:
        leave_if_worth_more
store_there:
        lda new
        eor other_search                ; bit 5 is now that of this search
        sta (table_ptr),y
        jsr find_back
        lda now_hash+2*PAST,x
        sta (table_ptr),y
        on 2
        open
        lda now_hash+3*PAST,x
        sta (table_ptr),y
        on 1
        lda now_hash+PAST,x
        sta (table_ptr),y
        on 1
        lda node_move_from,x
        sta (table_ptr),y
        on_over_hole
        lda node_move_to,x
        sta (table_ptr),y
        on_over_hole
        lda found_score
        sta (table_ptr),y
        on 1
        lda found_score+1
        sta (table_ptr),y
        close
9:      rts

; As in table.s.
table_read:
        on 3
        open
        lda (table_ptr),y
        sta mv_from
        jsr over_hole
        lda (table_ptr),y
        sta mv_code
        and #0x77
        sta mv_to
        jsr over_hole
        lda (table_ptr),y
        sta found_score
        on 1
        lda (table_ptr),y
        sta found_score+1
        close
        lda found_score+1
        branch_if_no_mate 1f
        lda found_score+1
        eor #0x80
        jmp mate_away
1:      rts
over_hole:
        on_over_hole
        rts

        .section .eval.code,"ax"        ; where there is room for it
mate_away:
        away
        .text
