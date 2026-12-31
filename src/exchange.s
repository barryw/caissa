; What puts moves in order: which moves can be taken from the hash table or the killers, what a
; capture wins or loses, and which move of a node's list is the next.
;
; A list is the node's untried moves, from losing up to end, both addresses in storage_from; the
; to bytes are STORAGE_MOVES further on. Both routines that choose a move take it: the last of
; the list fills its place, and end goes down by one.
;
; Patched operands, each written in every call before it is used: the steps that SBX subtracts, at
; pseudo_step and least_step; at quiet_from, quiet_to and quiet_key addresses, at quiet_same and
; quiet_best what is compared.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"

        .text
        .globl move_pseudo_legal, is_quiet, exchange_ok, take_best_capture, wins_too_little
        .globl find_best_quiet, add_history, halve_history
        .globl pseudo_step, least_step
        .globl quiet_from, quiet_same, quiet_to, quiet_key, quiet_best, quiet_end

; ---- which moves are possible ----

; Would one of the generators make this move? For any 16 bits.
; In:  mv_from, mv_code: the bytes of the move; side, castle, ep, board.
; Out: carry set = yes; mv_to = the square in mv_code, in either case. Changes A, X, Y, V, 2 bytes
;      of scratch, pseudo_step.

        .set mover, scratch             ; type
        .set line, scratch+1            ; from JOINED, for the way from mv_to to mv_from

pseudo_no:
        clc
        rts
move_pseudo_legal:
        lda mv_code
        and #0x77
        sta mv_to
        tay
        ldx mv_from
        bmi pseudo_no
        lda board,x                     ; off the board it is a slot, no piece of either side
        eor side
        beq pseudo_no                   ; White, no piece
        cmp #KING+1
        bcs pseudo_no                   ; the enemy's, or Black, no piece
        sta mover
        lda board,y
        beq 1f
        eor side
        cmp #KING+1
        bcc pseudo_no                   ; onto a piece of his own
1:      txa
        sec
        sbc mv_to
        clc
        adc #0x78
        tay
        lda JOINED,y
        sta line
        ldy mover
        cpy #PAWN
        beq pseudo_pawn
        ldy mv_code
        cpy mv_to
        bne pseudo_no                   ; it promotes
        ldy mover
        cpy #KING
        beq 2f
        ldy board,x
        and ATTACKS,y
        beq pseudo_no
        lsr                             ; KNIGHT_JUMP
        bcs pseudo_yes
        lda line
2:      asl                             ; is it a line?
        bcc pseudo_no
        ldx line
        lda TOWARD-0xA0,x
        sta pseudo_step+1
        ldx mv_from
        lda #0xFF
pseudo_step:
        sbx #0                          ; X = (A and X) - step
        cpx mv_to
        beq pseudo_yes
        cpy #KING
        beq pseudo_castling
        ldy board,x
        beq pseudo_step                 ; Y = 0 is no king
        bne pseudo_no                   ; always
pseudo_yes:
        sec
        rts

pseudo_pawn:                            ; A = line, X = mv_from
        ldy board,x
        and ATTACKS,y
        tax
        ldy mv_to
        lda mv_code
        cmp mv_to
        beq 1f                          ; no promotion bits
        tya
        clc
        adc #0x10
        and #0x60
        bne 3f                          ; not on a last rank
1:      txa
        beq 2f
        lda board,y                     ; a capture
        bne pseudo_yes
        cpy ep
        beq pseudo_yes
        bne 3f                          ; always
2:      lda board,y                     ; a push
        bne 3f
        ldx #0x10                       ; a step, and the rank that two of them reach
        ldy #0x30
        lda side
        beq 4f
        ldx #0xF0
        ldy #0x40
4:      stx line
        txa
        clc
        adc mv_from
        cmp mv_to
        beq pseudo_yes
        tax
        clc
        adc line
        cmp mv_to
        bne 3f
        sty line
        and #0x70
        cmp line
        bne 3f
        lda board,x
        beq pseudo_yes
3:      clc
        rts

; The king goes further than one step. A right means that king and rook are at home.
pseudo_castling:
        ldx mv_from
        ldy side
        lda mv_to
        sec
        sbc mv_from
        cmp #2
        bne 2f
        lda CASTLE_LOST+7,y             ; by the rook when it moves
        and castle
        beq 3b
        lda board+1,x
        ora board+2,x
        bpl 4f                          ; always
2:      cmp #0xFE
        bne 3b
        lda CASTLE_LOST,y
        and castle
        beq 3b
        lda board-1,x
        ora board-2,x
        ora board-3,x
4:      eor #0xFF
        cmp #0xFF                       ; the carry is set if nothing stands there
        rts

; Is a move quiet, one that gen_quiets makes? Any move from the hash table will do, for it need not be
; pseudo-legal here: from an empty square to another the answer is yes.
; In:  mv_from; mv_to, which must be set: a move from the table brings only mv_code; ep, board.
; Out: carry set = yes. Changes A, X, Y.
is_quiet:
        ldy mv_to
        lda board,y
        bne 1f
        ldx mv_from
        lda board,x
        and #7
        eor #PAWN
        bne 2f
        cpy ep
        beq 1f
        cpy #0x68
        bcs 1f
        cpy #0x10
        rts
1:      clc
        rts
2:      sec
        rts

; ---- exchanges ----

; Does a capture or a promotion lose nothing, once all captures on its square are played out?
; exchange_sign >= 0 in the model, but the answer ends as soon as it is known. need is what the
; other side stands to win if it captures next: the capturing piece less what it took. If need
; is not above 0 the move is good, whatever follows, unless a pawn recaptures and promotes. That
; settles captures by pawns, promoting or not, and by the king too.
;
; Else the pieces that capture leave the board one by one, so that those behind them appear.
; Their squares are on the stack, and slots still knows them.
;
; In:  mv_from, mv_to, mv_code; side, ep, board, lists; a pseudo-legal move of the kind that
;      gen_captures makes.
; Out: carry set = it loses nothing. Board as before. Changes A, X, Y, V, 10 bytes of scratch,
;      least_step. Up to 33 bytes of stack, one for each piece, and 4.

        .set need, scratch
        .set piece, scratch+1           ; that moves
        .set prey, scratch+2            ; side that is captured from next
        .set won, scratch+3             ; what the mover's side has won when it is to capture next
        .set best, scratch+4            ; type of the least piece that can capture
        .set best_line, scratch+5       ; as attack_scan has it; bit 7 clear for a knight
        .set this_line, scratch+6
        .set best_square, scratch+7
        .set go_on, scratch+8           ; vector

exchange_ok:
        ldx mv_from
        ldy board,x
        lda VALUE,y
        ldx mv_to
        ldy board,x
        sec
        sbc VALUE,y
        sta need
        beq 1f
        bcs 2f
1:      cpx #0x10                       ; his pawn may promote on the mover's first rank
        bcc exchange_home
        cpx #0x70
        bcs exchange_home
        sec
exchange_yes:
        rts
exchange_home:
        jsr is_home
        sec
        bne exchange_yes
        ldx mv_from
        lda board,x
        and #7
        cmp #KING                       ; sure not to be taken, as the move is legal
        beq exchange_yes
        bne 3f                          ; always
2:      cmp #1                          ; only a pawn that takes nothing
        bne 3f
        cpx ep
        beq exchange_yes
3:      ldx mv_from
        ldy board,x
        sty piece
        lda #0
        sta board,x
        ldy mv_to
        lda side
        clv
        jsr attack_scan
        bcc exchange_safe
        sta this_line
        bmi 4f
        ldx #KNIGHT
4:      lda VALUE,x
        beq exchange_long               ; a king may capture, or not
        cmp need
        bcs exchange_long
; He wins, even if that piece is lost. But a pawn that recaptures may promote.
        lda mv_to
        adc #0x10
        and #0x60
        beq exchange_long               ; else the carry is clear: no
5:      lda piece
        ldx mv_from
        sta board,x
        rts
exchange_safe:
        sec
        bcs 5b                          ; always

exchange_long:                          ; X = piece, this_line
        lda #NONE
        pha
        lda mv_from
        pha
        lda side
        sta prey
        jsr take_known                  ; the enemy captures
1:      bcc exchange_good               ; or cannot
        lda best_square
        pha
        ldx best
        ldy need
        beq 2f
        bpl 3f
2:      cpx #PAWN                       ; only a new queen makes it worth his while
        bne exchange_good
3:      lda VALUE,x                     ; that queen is worth 8 more, and so is need
        sec
        sbc need
        sta won
        bpl 4f
        jsr is_last                     ; can a new queen make up for it?
        bne exchange_no
4:      jsr take_next                   ; the mover's side captures
        bcc exchange_put_back           ; or cannot: no
        lda best_square
        pha
        ldx best
        lda won
        bpl 5f
        cpx #PAWN                       ; it wins 8 more, and need has 8 more
        bne exchange_no
5:      lda VALUE,x
        sec
        sbc won
        sta need
        beq 6f
        bpl 7f
6:      jsr is_home
        bne exchange_good
7:      jsr take_next
        jmp 1b
exchange_good:
        sec
        bcs exchange_put_back           ; always
exchange_no:
        clc
exchange_put_back:                      ; keeps the carry
        pla
        bmi 1f
        tay
        ldx slots,y
        lda list_piece-0xA0,x
        sta board,y
        bpl exchange_put_back           ; always
1:      rts

; Z set if mv_to is on the first rank of the side to move; is_last: on its last. Changes A, X.
is_last:
        lda #0x70
        .byte 0x2C                      ; BIT, to skip the next
is_home:
        lda #0
        eor mv_to
        ldx side
        beq 2f
        eor #0x70
2:      and #0x70
        rts

; The other side captures next: the least valuable piece that attacks mv_to leaves the board.
; Between equals the lowest line of LINE_STEP in the model comes first.
; Out: carry set = best, best_square; clear = nothing can capture. Changes A, X, Y, V.
take_next:
        lda prey
        eor #BLACK
        sta prey
        ldy mv_to
        clv
        jsr attack_scan
        bcc 9f
        sta this_line
take_known:                             ; X = piece on this_line, the first that attacks
        lda #KING+1
        sta best
        ldy mv_to
        bit this_line                   ; sets V too, but this_line has bit 6 clear
        bpl least_knight
least_line:
        txa
        and #7
        cmp best
        beq 1f                          ; equals replace, as the lines go down
        bcs 2f
1:      sta best
        lda this_line
        sta best_line
2:      ldx this_line
        lda GO_ON-0x80,x
        sta go_on
        lda GO_ON-0x7F,x
        sta go_on+1
        lda prey
        jsr 8f
        bcc least_found
        sta this_line
        bmi least_line
least_knight:                           ; and nothing after it
        lda #KNIGHT
        cmp best
        bcs least_found
        sta best
        lda prey
        eor #KNIGHT+BLACK
        sta this_line
        ldx #16                         ; one of the 8 is there
3:      dex
        dex
        lda mv_to
        clc
        adc JUMPS,x
        tay
        bmi 3b                          ; off the board, where there may be no edge
        lda board,y
        cmp this_line
        bne 3b
        tya
        tax
        bpl least_leaves                ; always
8:      jmp (go_on)

least_found:
        ldx best_line
        lda STEPS-0x80,x
        sta least_step+1
        ldx mv_to
        lda #0xFF
least_step:
        sbx #0                          ; X = X - step
        ldy board,x
        beq least_step
least_leaves:
        stx best_square
        lda #0
        sta board,x
        ldy best
        cpy #KING
        beq 1f
        sec
9:      rts
1:      lda prey                        ; is anything left that would take the king?
        eor #BLACK
        ldy mv_to
        clv
        jsr attack_scan
        bcs 2f
        sec
        rts
2:      ldx best_square
        lda prey
        eor #KING+BLACK
        sta board,x
        clc
        rts

; By line of attack_scan: where it goes on after it.
GO_ON:
        .irp n, 1,2,3,4,5,6,7
        .word attack_line_\n
        .endr
        .word attack_knights
; What SBX subtracts for each line, and between these a knight's jumps.
STEPS:
        .byte 0x11,0x21, 0x0F,0x1F, 0xF1,0x12, 0xEF,0x0E, 0x10,0xF2, 0xF0,0xEE, 0x01,0xE1, 0xFF,0xDF
        .set JUMPS, STEPS+1

; ---- taking a capture ----

        .set to_list, scratch+2         ; pointer: losing + STORAGE_MOVES
        .set last, scratch+4            ; index of the last move from losing on
        .set chosen, scratch+5
        .set attacker, scratch+6
        .set index, scratch+7
        .set code, scratch+7            ; the move's to byte

        .macro open_list                ; A = last
        lda losing
        clc
        adc #<STORAGE_MOVES
        sta to_list
        lda losing+1
        adc #>STORAGE_MOVES
        sta to_list+1
        lda end                         ; one less, as the carry is clear
        sbc losing
        sta last
        .endm

; Takes the capture that wins the most, a new queen counting as one more; of these, the one by
; the least piece; of these, the first.
; In:  losing < end, side, ep, board, the list: up to 128 moves that gen_captures made.
; Out: mv_from, mv_to, mv_code; end; victim = the piece taken, plus QUEEN for a new queen; or, if
;      nothing is taken, 0, plus QUEEN, plus 8 if Black does not move. Changes A, X, Y, C, V,
;      8 bytes of scratch.
take_best_capture:
        open_list
        tay
        sta chosen
        lda #0
        sta victim
capture_look:
        lax (to_list),y
        cpx #0x70                       ; the last ranks, and where the bits of a promotion lead
        bcs capture_edge
        cpx #0x10
        bcc capture_edge
        lda board,x
        beq capture_ep
capture_known:
        cmp victim
        bcc capture_next
        beq capture_tie
        sta victim
capture_better:
        sty chosen
capture_next:
        dey
        bpl capture_look

; Takes the move chosen from the list.
take:
        ldy chosen
        lax (losing),y
        stx mv_from
        lda (to_list),y
        sta mv_code
        and #0x77
        sta mv_to
        cpy last
        beq 1f
        ldy last
        lax (losing),y
        lda (to_list),y
        ldy chosen
        sta (to_list),y
        txa
        sta (losing),y
1:      lda end
        bne 2f
        dec end+1
2:      dec end
        rts

capture_ep:
        lda side
        eor #BLACK+PAWN
        bne capture_known               ; always

; Which piece is less? Of equals, this one, as it stands before the other.
capture_tie:
        lax (losing),y
        lda board,x
        sta attacker
        sty index
        ldy chosen
        lax (losing),y
        lda board,x
        ldy index
        cmp attacker
        bcs capture_better
        bcc capture_next                ; always

capture_edge:                           ; does a pawn promote?
        stx code
        lax (losing),y
        lda board,x
        eor side
        cmp #PAWN
        beq 1f
        ldx code
        lda board,x
        bne capture_known               ; always
1:      lda code
        and #0x77
        tax
        lda board,x
        bne 2f
        lda side
        eor #BLACK
2:      cpx code
        bne 3f
        clc
        adc #QUEEN
3:      jmp capture_known

; Delta pruning: does the capture just taken, the best one left, win too little to reach alpha?
; Then the best score so far becomes the most it could have reached. alpha is never below it.
; In:  victim, as take_best_capture left it; side, others, ply; node_alpha, node_best at ply.
; Out: carry set = yes, and node_best at ply is raised. Changes A, X, Y, V, 1 byte of
;      scratch.
        .set short_by, scratch+1
wins_too_little:
        ldy others
        lda side
        bne 1f
        ldy others+1
1:      dey
        beq 3f                          ; the last piece besides the king
        eor #BLACK
        eor victim
        cmp #QUEEN
        bcs 3f
        tay
        ldx ply
        lda node_alpha_low,x            ; as an unsigned number, for it can be over 32767
        sec
        sbc node_best_low,x
        sta short_by
        lda node_alpha_high,x
        sbc node_best_high,x
        cmp DELTA_HIGH,y
        bne 2f
        lda short_by
        cmp DELTA_LOW,y
2:      bcc 3f
        clc
        lda node_best_low,x
        adc DELTA_LOW,y
        sta node_best_low,x
        lda node_best_high,x
        adc DELTA_HIGH,y
        sta node_best_high,x
        sec
        rts
3:      clc
        rts

.if CLASSIC
DELTA_LOW:
        .byte 72, 172, 452&0xFF, 502&0xFF, 702&0xFF
DELTA_HIGH:
        .byte 0, 0, 452>>8, 502>>8, 702>>8
.else
DELTA_LOW:
        .byte 100, 200, 480&0xFF, 530&0xFF, 730&0xFF
DELTA_HIGH:
        .byte 0, 0, 480>>8, 530>>8, 730>>8
.endif

; ---- quiet moves ----

        .section .text.still,"ax"       ; its loop fits in the page there, whatever else grows

; Takes the quiet move with the most history, of equals the last; if none has any, the last.
; In:  losing < end, board, history, the list: under 256 moves that gen_quiets made.
; Out: mv_from, mv_to, mv_code; end; Z set = none has any. Changes A, X, Y, C, V, 8 bytes of
;      scratch, quiet_from, quiet_same, quiet_to, quiet_key, quiet_best.
find_best_quiet:
        open_list
        sta chosen
        tay
        iny                             ; so the addresses are one less, and the last move is 1
        lda to_list
        sec
        sbc #1
        sta quiet_to+1
        lda to_list+1
        sbc #0
        sta quiet_to+2
        lda losing
        sec
        sbc #1
        sta quiet_from+1
        lda losing+1
        sbc #0
        sta quiet_from+2
        lda #1
        sta quiet_best+1
        lda #NONE
        sta quiet_same+1
quiet_from:
        ldx storage_from,y
quiet_same:
        cpx #0                          ; the square of the move before: most often the same
        bne quiet_piece
quiet_to:
        ldx storage_to,y
quiet_key:
        lda history,x                   ; the row of the piece
quiet_best:
        cmp #0                          ; the best key and one
        bcs quiet_better
quiet_next:
        dey
        bne quiet_from
quiet_end:
        jsr take
        lda quiet_best+1
        cmp #1
        rts

quiet_piece:
        stx quiet_same+1
        lda board,x
        tax
        lda HISTORY_LOW,x
        sta quiet_key+1
        lda HISTORY_PAGE,x
        sta quiet_key+2
        bne quiet_to                    ; always

quiet_better:                           ; the carry is set
        dey
        sty chosen
        iny
        adc #0                          ; the key and one
        sta quiet_best+1
        bne quiet_next
        beq quiet_end                   ; it was 255: nothing is better

        .text
; ---- history ----

        .set bonus, scratch
        .set row, scratch+1             ; pointer

; Counts a quiet move that refuted a node. If its entry would go over 255, all are halved first.
; In:  A = depth, 1 or more; mv_from, mv_to; board, before the move; history.
; Out: history. Changes A, X, Y, C, V, 3 bytes of scratch.
add_history:
        cmp #7
        bcc 1f
        lda #7
1:      tax
        lda BONUS,x
        sta bonus
        ldx mv_from
        ldy board,x
        lda HISTORY_LOW,y
        sta row
        lda HISTORY_PAGE,y
        sta row+1
        ldy mv_to
        lda (row),y
        clc
        adc bonus
        bcc 2f
        jsr halve_history
        lda (row),y
        clc
        adc bonus
2:      sta (row),y
        rts

; Halves all entries. Out: history. Changes X, C. A search begins with it.
halve_history:
        ldx #0
1:      lsr history,x
        lsr history+0x100,x
        lsr history+0x200,x
        inx
        bne 1b
        rts
