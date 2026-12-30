; What the search asks of the lists: the evaluation against a bare king, whether there is room for
; the moves of a node, whether a side has more than pawns; and how far the 50-move rule is.
;
; Against a bare king hardly ever counts, so evaluate_bare is short, not fast. It walks a list
; from its king on, up to LIST_END, which looks like a living piece of type 0.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"

        .text
        .globl count_pieces, pieces                     ; for api.s
        .globl evaluate_bare, has_room, has_piece, fifty_out_of_reach

; ---- a bare king ----

        .set score, scratch             ; 2 bytes
        .set king, scratch+2            ; squares: of the king that has pieces,
        .set bare, scratch+3            ;   and of the other
        .set pieces, scratch+4          ; knights, and a bit for each colour of bishop's squares
        .set steps, scratch+5
        .set low, scratch+5
        .set file, scratch+6
        .set against, scratch+7         ; 0 if the king that has pieces is to move
        .set MOST_BARE, 0x8000+10000-768        ; what leaves room for 24 steps
        .set LEAST_BARE, 0x8000-10000+768

; The rest of evaluate, when a side has only its king: a draw if the other cannot mate, else what
; the network says and 32 for each step that leads to mate. evaluate_net comes first, for in a
; deep position it takes all of scratch.
;
; The model limits the network's score so that the sum stays within 10,000. No position comes near
; that limit: gen_tables.c works it out from the weights and refuses them otherwise. The score of Classic, from
; evaluate_terms, does come near it, with seven queens or more, and is limited here.
; In:  as evaluate_net; others, of which one is 0; lists. Out: A = score, low byte; X = high byte.
;      Changes Y, V, scratch.
evaluate_bare:
        .if CLASSIC
        jsr evaluate_terms
        .else
        jsr evaluate_net
        .endif
        sta score
        stx score+1
        ldx #0
        ldy #BLACK_LIST
        lda others
        bne 1f
        ldx #BLACK_LIST
        ldy #0
1:      txa
        lsr
        lsr
        .if BLACK_LIST/4 != BLACK
        .error "a list's place must give its side"
        .endif
        eor side
        sta against
        lda list_sq,x
        sta king
        lda list_sq,y
        sta bare

; Can the pieces of list X mate? Not a lone knight or bishop, two knights, or bishops that all
; stand on one colour.
        lda #0
        sta pieces
        jsr count_pieces
        bcs can_mate
        lda pieces
        cmp #0x10                       ; is there a bishop?
        and #0x0F
        bcc 1f
        adc #1                          ; and the carry: he counts as two knights
1:      cmp #3
        bcs can_mate
        lda #0
        ldx #0x80
        rts

; How far the bare king is from the centre, two for each step, and how near the other king is: 0
; to 24. Files first, then ranks.
can_mate:
        .if CLASSIC
        ldx against
        bne 1f
        lda score
        cmp #<(MOST_BARE+1)
        lda score+1
        sbc #>(MOST_BARE+1)
        bcc 3f
        lda #<MOST_BARE
        ldx #>MOST_BARE
        bne 2f                          ; always
1:      lda score
        cmp #<LEAST_BARE
        lda score+1
        sbc #>LEAST_BARE
        bcs 3f
        lda #<LEAST_BARE
        ldx #>LEAST_BARE
2:      sta score
        stx score+1
3:
        .endif
        lda #0xFE                       ; each axis has 1 too much
        sta steps
        jsr axis
        ldx #4
1:      lsr king
        lsr bare
        dex
        bne 1b
        jsr axis                        ; leaves steps in A

; Times 32, for the side to move or against it.
        ldx against
        beq 3f
        lda #0
        sec
        sbc steps
3:      ldx #0
        stx low
        ldx #3
4:      cmp #0x80
        ror
        ror low
        dex
        bne 4b
        tax                             ; the carry is clear
        lda low
        adc score
        tay
        txa
        adc score+1
        tax
        tya
        rts

; Adds to steps: twice what bare is off the centre, and 8 less what it is apart from king.
axis:
        lda bare
        and #7
        sta file
        cmp #4
        bcs 1f
        eor #7
1:      asl                             ; 8 for the centre, 2 more for each step
        adc steps
        sta steps
        lda king
        and #7
        sec
        sbc file
        bcc 2f
        eor #0xFF                       ; and one, by the carry
2:      adc steps
        sta steps
        rts

; Adds the knights and bishops of a list to pieces, unless something else alone can mate.
; In:  X = place of the king in the lists. Out: carry set = a pawn, rook or queen, or bishops on both
;      colours in pieces. Then pieces is not complete; else X = the end of the list. Changes A.
count_knight:
        inc pieces
count_pieces:
        inx
        lda list_sq,x
        bmi count_pieces
        lda list_piece,x
        and #7
        cmp #KNIGHT
        beq count_knight
        bcc 2f                          ; a pawn, or 0 at the end
        cmp #BISHOP
        bne 1f                          ; the carry is set
        lda list_sq,x
        and #0x11
        adc #0x0E
        and #0x10                       ; the colour: bits 0 and 4 differ
        adc #0x10
        ora pieces
        sta pieces
        cmp #0x30                       ; both
        bcc count_pieces
1:      rts
2:      cmp #PAWN                       ; clears the carry for 0
        rts

; ---- limits of a node ----

; Is there room for all moves of the position, whatever they are, from end on? Only for an end with
; fewer than 321 places after it, the most moves of any position: with more the answer is yes.
; In:  end, side, lists. Out: carry set = yes. Changes A, X, Y, V, 2 bytes of scratch.
        .set needed, scratch            ; where they would end
has_room:
        lda end
        sta needed
        lda end+1
        sta needed+1
        lda side
        beq 1f
        lda #BLACK_LIST
1:      tax
2:      lda list_sq,x
        bmi 4f
        lda list_piece,x
        and #7
        beq 5f
        tay
        lda MOST_MOVES-2,y
        cpy #PAWN
        bne 3f
        lda list_sq,x
        ldy side
        beq 6f
        eor #0x70
6:      cmp #0x60                       ; one step from promotion?
        lda #4
        bcc 3f
        lda #12
3:      clc
        adc needed
        sta needed
        bcc 4f
        inc needed+1
4:      inx
        bne 2b                          ; always
5:      lda #<storage_to
        cmp needed
        lda #>storage_to
        sbc needed+1
        rts

MOST_MOVES:                             ; by type, from the knight on; that of a pawn is above
        .byte 8, 13, 14, 27, 8

; Has the side to move anything but its king and pawns? In: side, lists. Out: carry set = yes.
; Changes A, X.
has_piece:
        lda side
        beq 1f
        lda #BLACK_LIST
1:      tax
2:      inx
        lda list_sq,x
        bmi 2b
        lda list_piece,x
        and #7
        cmp #PAWN                       ; the carry is clear only for the end of the list
        beq 2b
        rts

; Can no line from here come to 100 half-moves? In: ply, halfmoves. Out: carry set = none can; X =
; ply. Changes A, V.
fifty_out_of_reach:
        ldx ply
        txa
        clc
        adc #99-32
        cmp halfmoves,x
        rts
