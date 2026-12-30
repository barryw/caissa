; The opening book, in an image with BOOK=1. It is made by tools/train/make_book.py, from the engine's own play.
;
; book.bin has the number of entries, 2 bytes, and for each bits 8 to 31 of the position's hash, low byte
; first, and the move as the parameter block has it. The hash is that of side, castling rights and an en passant
; square where such a capture is legal, too, so an entry is found by whatever moves the position came about.
; No two entries have the same 24 bits. Another position may have those of an entry, 1 in 41,000: if the
; move is legal there, it is played.

        .include "layout.inc"

        .if BOOK

        .set ENTRY_SIZE, 5
; The search's, free until it begins.
        .set place, alpha               ; address of the entry
        .set blocks, depth              ; of 256 entries, that are left after those X counts

        .section .text.book,"ax"
        .globl book_or_search

; Instead of search_run. If the host wants the book and that has a legal move, the move goes to the parameter
; block with score, nodes and depth 0, and nothing else is changed; if not, the search.
book_or_search:
        lda FLAGS
        lsr
        bcc no_book
        lda book+1
        sta blocks
        ldx book
        lda #<(book+2)
        sta place
        lda #>(book+2)
        sta place+1
next_entry:
        txa
        bne 1f
        dec blocks
        bmi not_found
1:      dex
        ldy #0
        .irp k, 1,2,3
        lda (place),y
        cmp now_hash+PAST*\k
        bne 2f
        iny
        .endr
        lda (place),y
        sta mv_from
        iny
        lda (place),y
        sta mv_code
        jsr move_pseudo_legal           ; as make does
        bcc not_found
        jsr in_check
        sta checker
        jsr move_legal
        bcc not_found
        lda mv_from
        sta BEST
        lda mv_code
        sta BEST+1
        lda #0
        ldx #DEPTH_DONE-SCORE
1:      sta SCORE,x                     ; to DEPTH_DONE
        dex
        bpl 1b
        rts
2:      lda place
        clc
        adc #ENTRY_SIZE
        sta place
        bcc next_entry
        inc place+1
        bne next_entry                  ; always
not_found:                              ; this took up to 20,000 cycles, and the search will not ask for 36,000
        jsr poll
no_book:
        jmp search_run

        .section .book,"a"
        .globl book
book:
        .if CLASSIC                     ; which has nothing of the network, so a book of its own
        .incbin "book_classic.bin"
        .else
        .incbin "book.bin"
        .endif

        .endif
