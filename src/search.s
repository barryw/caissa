; The search: iterative deepening, and one loop over the plies for all nodes.
;
; It does what iterate() of the model does, but in one piece and without a call for each node: open
; begins the node on the board; next finds its next move and try searches it, which opens the node
; after it; when a score is known, returned gives it to the node before. So a line takes no stack
; at all, and a node keeps what it needs in the arrays by ply of layout.inc. While it is the node
; on the board, end, losing and checker are its own.
;
; A score is the score + 0x8000. A best score with high byte 0 stands for none yet, and a window that is
; open to a side has a bound past all scores.
;
; Whether the search has to end is asked in two places: at look, before every step of a node, which may be
; one move that turns out illegal; and in count_node, before a pass or a move searched again. Until a move
; is known at the root the search goes on all the same.
;
; Patched operands: the distance at stage_jump, written on every pass before it is used; the low byte of
; the address at look, written by api.s before each search.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In, and on return unless named under Out.

        .include "layout.inc"

        .text
        .globl report, look, table_clock, search_run, search_clear, search_end, stage_from, stage_make_quiets, stage_quiets, MARGIN_LOW, MARGIN_HIGH

; node_flags.
        .set RAISED, 0x80               ; a move beat alpha: the best score is exact, or a bound below
        .set QUIESCENT, 0x40            ; depth 0 and not in check
        .set FUTILE, 0x20               ; no quiet move can reach alpha

; node_try: how the move is searched.
        .set PASS, 0x80
        .set REDUCED, 0x40              ; with a ply less; only with NARROW
        .set NARROW, 0x20               ; in the window of one point above alpha

; node_stage is the distance from stage_jump to what comes next; link.ld checks that none is too far.
        .set STAGE_PASS, stage_pass-stage_from
        .set STAGE_HASH, stage_hash-stage_from
        .set STAGE_MAKE_CAPTURES, stage_make_captures-stage_from
        .set STAGE_CAPTURES, stage_captures-stage_from
        .set STAGE_KILLER_2, stage_killer_2-stage_from
        .set STAGE_MAKE_QUIETS, stage_make_quiets-stage_from
        .set STAGE_KNOWN_QUIETS, stage_known_quiets-stage_from
        .set STAGE_QUIETS, stage_quiets-stage_from
        .set STAGE_LOSING, stage_losing-stage_from

        .set ASPIRATION, 50-4*CLASSIC
        .set WINNING, 1000+0x8000
        .set LMR_MOVES, 4
        .set MAX_PLY, 32
        .set MOST_MOVES_EVER, 321

        .if CLASSIC == 0
        .set evaluate_near, evaluate    ; the network has no estimate
        .endif

        .set trial, scratch             ; 2 bytes: evaluation and margin
        .set entry, scratch+5           ; table_read leaves it alone

; ---- a search ----

; Searches the position until a limit is reached.
; In:  the position at ply 0; NODES and DEPTH, 0 for no limit; STOPPED, and look patched; history, table
;      and other_search as the last search or search_clear left them.
; Out: in the parameter block, see report: the move, 0 if there is none; its score; the nodes; the depth
;      completed; the position as before. Changes all but fullmove, past_hash and what else is of the game.
search_run:
        lda #0
        sta ply
        sta reached
        sta best_from
        sta best_to
        ldx #127
1:      sta killer_from,x               ; and killer_to
        dex
        bpl 1b
        ldx #3
2:      lda NODES,x                     ; counts up to 0, which is one node too many
        eor #0xFF
        sta nodes,x
        dex
        bpl 2b
        lda other_search
        eor #0x20
        sta other_search
        jsr halve_history
        jsr eval_reset
        jsr evaluate
        sta best_score
        stx best_score+1
        jsr in_check
        sta checker

next_depth:
        lda #1
        sta window+1
        lda #0xFF
        sta window+3
        lda reached
        cmp #2
        bcc search_root
        lda best_score+1
        tay
        asl
        eor best_score+1
        bpl search_root                 ; a mate
        lda best_score
        sec
        sbc #ASPIRATION
        sta window
        tya
        sbc #0
        sta window+1
        lda best_score
        clc
        adc #ASPIRATION
        sta window+2
        tya
        adc #0
        sta window+3
search_root:
        ldx #3
1:      lda window,x
        sta alpha,x
        dex
        bpl 1b
        ldx reached
        inx
        stx depth
        lda #<storage_from
        sta end
        lda #>storage_from
        sta end+1
        sta seen                        ; nothing is known: it is over WAITS_CAPTURE
        jmp open_look

root_done:                              ; X = 0
        lda best_from
        ora best_to
        bne 1f
        jsr root_score                  ; mate or stalemate
        jmp finish
1:      lda node_flags
        bpl 2f
        lda best_score
        cmp window+2
        lda best_score+1
        sbc window+3
        bcs 3f
        inc reached
        jsr report                      ; A = reached
        cmp DEPTH
        beq finish
        cmp #MAX_PLY
        bne next_depth
        beq finish                      ; always
2:      lda window                      ; all moves failed low: the score is again the last
        clc
        adc #ASPIRATION
        sta best_score
        lda window+1
        adc #0
        sta best_score+1
        lda #1
        sta window+1
        sta TROUBLE
        bne search_root                 ; always
3:      lda #0xFF
        sta window+3
        bne search_root                 ; always

; Counts a node about to be searched. If a limit forbids it, the search ends here. Out: X = ply. Changes A,
; Y, C, V.
count_node:
        jsr poll
        bne 2f
        inc nodes
        bne 3f
count_high:                             ; nodes is 0
        inc nodes+1
        bne 3f
        inc nodes+2
        bne 3f
        inc nodes+3
        bne 3f                          ; all are 0
        jsr any_nodes
        beq 3f                          ; no limit: this is the first node, counted from -1
        ldx #3
1:      dec nodes,x
        dex
        bpl 1b
2:      pla
        pla
        jmp unwind
3:      rts
unwind_ply:
        jsr take_back
unwind:
        lda ply
        bne unwind_ply
finish:

; Writes what the search has found to the parameter block, after every iteration and at its end. A host may look
; at any moment and goes by DEPTH_DONE, so that is 0 while the others are written. Out: A = reached. Changes X,
; Y, C, V.
; Most of it lies behind the search, which so has the pages it was timed for.
report:
        lda #0
        sta DEPTH_DONE
        lda best_from
        sta BEST
        jmp report_rest

; Takes back the move or pass searched at the ply before. Out: X = ply; checker. Changes
; A, Y, V, scratch. not_above and raise do the same in line.
take_back:
        ldx ply
        lda node_try-1,x
        bpl 1f
        jsr unmake_null
        jmp 2f
1:      jsr unmake
2:      ldx ply
        lda node_checker,x
        sta checker
        rts

; The move searched at the root is the best so far, with this value.
root_better:
        lda undo_from
        sta best_from
        lda undo_to
        sta best_to
root_score:
        lda value
        sta best_score
        lda value+1
        sta best_score+1
        rts

; ---- the next move ----

; Goes to \to if mv_ is the hash move. In: X = ply. Changes A.
        .macro if_hash_move to
        lda mv_from
        cmp node_hash_from,x
        bne not_\@
        lda mv_code
        cmp node_hash_to,x
        beq \to
not_\@:
        .endm

; Is the list empty? Out: Z set = yes. Changes A.
is_empty:
        lda end
        cmp losing
        bne 1f
        lda end+1
        cmp losing+1
1:      rts

; The node is futile and known to have a legal move. Its score is one no better than alpha.
leave_out_quiets:                       ; X = ply
        lda node_alpha_low,x
        sta node_best_low,x
        lda node_alpha_high,x
        sta node_best_high,x
        lda losing
        sta end
        lda losing+1
        sta end+1
        jmp to_losing

stage_make_quiets:
        lda node_flags,x
        and #FUTILE
        beq 1f
        lda node_best_high,x
        bne leave_out_quiets
        lda #STAGE_QUIETS               ; any one of them will do: no order
        .byte 0x2C                      ; BIT, to skip the next
1:      lda #STAGE_KNOWN_QUIETS
        sta node_stage,x
        jsr gen_quiets
        jmp next

stage_hash:
        lda #STAGE_MAKE_CAPTURES
        sta node_stage,x
        lda node_hash_from,x
        sta mv_from
        lda node_hash_to,x
        sta mv_code
        jsr move_pseudo_legal
        bcc next
        jsr move_legal
        bcc next
        bcs to_try                      ; always

stage_killer_2:
        lda #STAGE_MAKE_QUIETS
        sta node_stage,x
        txa
        ora #MAX_PLY
        tay
        jmp killer
no_captures:
        ldx ply
        lda node_flags,x
        and #QUIESCENT
        bne to_close
stage_killer_1:
        lda #STAGE_KILLER_2
        sta node_stage,x
        txa
        tay
        jmp killer

; The node on the board goes on.
next:
        ldx ply
next_known:                             ; X = ply
        lda node_stage,x
next_stage:                             ; A = the stage, X = ply
        sta stage_jump+1
look:                                   ; keeps X and leaves Z set to go on
        lda STOPPED                     ; or, with a callback, a byte that is not 0: see search in api.s
        bne stopped
stage_jump:
        beq stage_jump                  ; always
stage_from:

to_close:
        jmp close_node
to_try: jmp try

stage_make_captures:
        lda #STAGE_CAPTURES
        sta node_stage,x
        jsr gen_captures
stage_captures:
        lda end
        cmp losing
        beq 3f
2:      jsr take_best_capture
        ldx ply
        lda node_flags,x
        and #QUIESCENT
        beq 1f
        jsr wins_too_little
        bcs to_close
        ldx ply
1:      if_hash_move next_known
        jsr move_legal
        bcc next
        jsr exchange_ok
        bcs to_try
        jmp losing_capture
3:      lda end+1
        cmp losing+1
        bne 2b
        beq no_captures                 ; always

stage_losing:
        jmp losing_move
stage_pass:
        jmp pass
stopped:                                ; but not before there is a move to play
        jsr poll
        beq stage_jump
        txa
        bne to_unwind
        lda best_from
        ora best_to
        beq stage_jump
to_unwind:
        jmp unwind
stage_known_quiets:                     ; X = ply
        lda end
        cmp losing
        bne 1f
        lda end+1
        cmp losing+1
        beq no_quiets
1:
        jsr find_best_quiet
        bne 7f
        ldx ply
        lda #STAGE_QUIETS
        sta node_stage,x
7:      lda mv_from
        jmp 2f
stage_quiets:
        lda end
        cmp losing
        beq 5f
1:      tay
        bne 6f
        dec end+1
6:      dec end
        inc end+1
        ldy #<STORAGE_MOVES
        lda (end),y
        dec end+1
        sta mv_code
        and #0x77
        sta mv_to
        ldy #0
        lda (end),y
        sta mv_from
2:      ldx ply                         ; A = mv_from
        ldy mv_code
        .irp first, node_hash, killer
        cmp \first\()_from,x
        bne 3f
        tya
        cmp \first\()_to,x
        beq skip_quiet
        lda mv_from
3:
        .endr
        cmp killer_from+MAX_PLY,x
        bne quiet_if_legal
        tya
        cmp killer_to+MAX_PLY,x
        bne quiet_if_legal
skip_quiet:
        jmp next
5:      lda end+1
        cmp losing+1
        beq no_quiets
        lda end
        bcs 1b                          ; always
no_quiets:
        jmp to_losing
try_first:
        lda halfmoves,x
        cmp #100
        txa
        beq 5f
        bcs to_draw                     ; in check but not mated
        bcc 6f                          ; always
5:      lda best_from
        ora best_to
        bne 6f
        lda mv_from                     ; better than none
        sta best_from
        lda mv_code
        sta best_to
6:      lda node_best_high,x
        bne try_after
        beq try_as                      ; always: nothing to compare with yet
to_draw:
        jmp leave_draw

; ---- searching a move ----

; Y = the place of a killer.
killer: lda killer_from,y
        sta mv_from
        lda killer_to,y
        sta mv_code
        if_hash_move skip_quiet
        jsr move_pseudo_legal
        bcc skip_quiet
        jsr is_quiet
        bcc skip_quiet
quiet_if_legal:
        jsr move_legal
        bcc skip_quiet
        ldx ply
        lda node_flags,x
        and #FUTILE
        beq 6f
        jmp leave_out_quiets

; One without history, after some others, is hardly the best: may a shallower search refute it?
6:      lda node_stage,x
        cmp #STAGE_QUIETS
        bne try
        lda node_tried,x
        cmp #LMR_MOVES
        bcc try
        lda node_depth,x
        cmp #3
        bcc try
        lda checker
        bpl try
        jsr fifty_out_of_reach
        bcc try
        lda #NARROW+REDUCED
        bne try_as                      ; always

; Searches the move in mv_.
try:
        ldx ply
        lda node_tried,x
        beq try_first
try_after:
        lda node_depth,x
        beq try_as
        lda #NARROW
try_as:                                 ; A = node_try, X = ply
        sta node_try,x
        inc nodes
        bne 2f
        jsr count_high
2:      inc node_tried,x
        jsr make
        bcs 3f
        jsr in_check_after
        bcs 4f
        lda #NONE
        bne 4f                          ; always
3:      jsr in_check
4:      sta checker

; ---- opening a node ----

; Searches the position on the board for the ply before: its depth and window from there.
open_child:
        ldx ply
        sec
        lda #0
        sbc node_alpha_low-1,x
        sta beta
        lda #0
        sbc node_alpha_high-1,x
        sta beta+1
        ldy node_depth-1,x
        beq open_leaf
        lda checker
        bpl 1f
        dey
        lda node_try-1,x
        asl
        bmi 3f                          ; REDUCED
2:      sty depth
        beq open_wide                   ; node_try is 0
        ldy beta                        ; alpha = beta - 1
        lda beta+1
        cpy #1
        sbc #0
        dey
        sty alpha
        sta alpha+1
        jmp open
1:      lda node_try-1,x                ; a check costs no depth
        and #NARROW
        sta node_try-1,x
        bpl 2b                          ; always
3:
        .if CLASSIC                     ; from depth 4 on a ply less again, and from 6 on one more after 12 moves
        cpy #3
        bcc 5f
        dey
        cpy #4
        bcc 5f
        lda node_tried-1,x
        cmp #13
        bcc 5f
        dey
5:
        .endif
        dey                             ; from 2 or more
        bne 2b                          ; always
open_leaf:                              ; the last ply of depth has the whole window
        sty depth
open_wide:                              ; alpha = -beta of the ply before
        sec
        lda #0
        sbc node_beta_low-1,x
        sta alpha
        lda #0
        sbc node_beta_high-1,x
        sta alpha+1

; Begins the node on the board. In: alpha, beta, depth, checker, end; X = ply, over 0.
open:
        lda reversibles,x
        cmp #4
        bcc 3f
        jsr is_repetition
        bcs draw
        ldx ply
3:      lda halfmoves,x
        cmp #100
        bcc 1f
        lda checker
        bmi draw
1:      cpx #MAX_PLY
        beq 2f
        lda #<(storage_to-MOST_MOVES_EVER)
        cmp end
        lda #>(storage_to-MOST_MOVES_EVER)
        sbc end+1
        bcs open_look
        jsr has_room
        bcs open_look
; At the last ply or without room for moves the evaluation has to do.
2:      ldx ply
        lda halfmoves,x
        cmp #100
        bcs draw                        ; it may be mate, but that is left untested
        jsr update_late
        jsr evaluate
        jmp known
draw:   lda #0
        ldx #0x80
known:  sta value
        stx value+1
        jmp returned

open_look:
        lda seen
        beq 1f
        jmp open_seen
1:      sta mv_from                     ; not in the table, says make
        sta mv_code
; mv_from and mv_code hold the hash move, or 0.
open_static:
        lda depth
        bne open_deep
        lda checker
        bpl to_plain
        jsr evaluate_near
        sta value
        stx value+1
        cmp beta
        txa
        sbc beta+1
        bcc 2f
        jmp cut
2:      lda alpha
        cmp value
        lda alpha+1
        sbc value+1
        bcs 1f
        lda value
        sta alpha
        lda value+1
        sta alpha+1
1:      lda #QUIESCENT
        ldx value+1                     ; the best score
        jmp open_stage
open_deep:
        ldx ply
        bne 1f
        lda best_from                   ; the best of the iteration before
        ora best_to
        beq to_plain
        lda best_from
        sta mv_from
        lda best_to
        sta mv_code
to_plain:
        jmp open_plain
1:      lda checker
        bpl to_plain
        txa                             ; fifty_out_of_reach
        clc
        adc #99-MAX_PLY
        cmp halfmoves,x
        bcc to_plain
        jsr evaluate_near
        sta value
        stx value+1
        ldy depth
        cmp beta
        txa
        sbc beta+1
        bcc 2f
        cpy #4                          ; the carry is set
        bcs 1f
        lda value
        sec
        sbc MARGIN_LOW-1,y
        sta trial
        lda value+1
        sbc MARGIN_HIGH-1,y
        tax
        lda trial
        cmp beta
        txa
        sbc beta+1
        bcc 1f
        lda trial                       ; so far above beta that it will stay there
        sta value
        stx value+1
        jmp cut
1:      cpy #2
        bcc open_plain
        ldx ply
        lda node_try-1,x
        bmi open_plain
        jsr has_piece
        bcc open_plain
        ldy #STAGE_PASS
        lda #0
        beq open_moves                  ; always
2:      cpy #3
        bcs open_plain
        lda value
        cmp #<WINNING
        lda value+1
        sbc #>WINNING
        bcs open_plain
        lda value
        adc MARGIN_LOW-1,y
        sta trial
        lda value+1
        adc MARGIN_HIGH-1,y
        sta trial+1
        lda alpha
        cmp trial
        lda alpha+1
        sbc trial+1
        bcc open_plain
        lda #FUTILE
        bne open_flags                  ; always

open_plain:
        lda #0
open_flags:                             ; A = node_flags
        ldx #0                          ; no best score yet
open_stage:
        stx value+1
        ldy mv_from
        bne 1f
        ldy mv_code
        bne 1f
        ldy #STAGE_MAKE_CAPTURES
        .byte 0x2C                      ; BIT, to skip the next
1:      ldy #STAGE_HASH
        .byte 0x2C                      ; BIT, to skip the next
open_moves:                             ; Y = stage, A = node_flags = 0
        sta value+1
        ldx ply
        sta node_flags,x
        lda #0
        sta node_tried,x
        lda alpha
        sta node_alpha_low,x
        lda alpha+1
        sta node_alpha_high,x
        lda beta
        sta node_beta_low,x
        lda beta+1
        sta node_beta_high,x
        lda value
        sta node_best_low,x
        lda value+1
        sta node_best_high,x
        lda depth
        sta node_depth,x
        lda checker
        sta node_checker,x
        lda mv_from
        sta node_hash_from,x
        sta node_move_from,x
        lda mv_code
        sta node_hash_to,x
        sta node_move_to,x
        lda end
        sta losing
        sta start_low,x
        sta node_losing_low,x
        lda end+1
        sta losing+1
        sta start_high,x
        sta node_losing_high,x
        tya
        sta node_stage,x
        jmp next_stage

to_returned:
        jmp returned

; The position may be in the table.
open_seen:
        lda #0
        sta mv_from
        sta mv_code
        jsr table_find
        bcc open_late
        sta entry
        jsr table_read
        ldx ply
        beq 4f
        lda halfmoves,x
table_clock:
        cmp #100
        bcs 4f                          ; only mate or a draw is left
        lda entry
        and #0x1F
        cmp depth
        bcc 4f
        bit entry
        bvc 2f
        bmi to_returned
        bpl 3f                          ; always
2:      lda value                       ; a bound below
        cmp beta
        lda value+1
        sbc beta+1
        bcc 4f
        jmp cut
3:      lda alpha                       ; a bound above
        cmp value
        lda alpha+1
        sbc value+1
        bcs to_returned
4:      lda depth
        bne open_late
        lda checker
        bpl open_late
        jsr is_quiet
        bcc open_late
        lda #0                          ; quiescence has no quiet moves
        sta mv_from
        sta mv_code
open_late:
        jsr update_late
        jmp open_static

; About a pawn for each ply that is not searched, by depth: how far the evaluation must be above beta to
; end a node, or below alpha to leave out its quiet moves.
.if CLASSIC
MARGIN_LOW:
        .byte 65, 193, 335&0xFF
MARGIN_HIGH:
        .byte 0, 0, 335>>8
.else
MARGIN_LOW:
        .byte 100, 200, 300&0xFF
MARGIN_HIGH:
        .byte 0, 0, 300>>8
.endif

; The list is empty but for the losing captures before it.
to_losing:
        ldx ply
        lda #STAGE_LOSING
        sta node_stage,x
        lda start_low,x
        sta losing
        lda start_high,x
        sta losing+1
losing_move:
        jsr is_empty
        beq to_close_2
        ldy #0
        lda (losing),y
        sta mv_from
        inc losing+1
        ldy #<STORAGE_MOVES
        lda (losing),y
        dec losing+1
        sta mv_code
        and #0x77
        sta mv_to
        inc losing
        bne 1f
        inc losing+1
1:      jsr save_losing
        jmp try
to_close_2:
        jmp close_node

; Passes, to see whether that is good enough already.
pass:
        lda #STAGE_HASH
        sta node_stage,x
        lda #PASS
        sta node_try,x
        sta seen                        ; nothing is known of the position after it
        jsr count_node
        jsr make_null
        ldx ply
        lda node_depth-1,x
        sec
        sbc #3
        bcs 1f
        lda #0
1:      sta depth
        sec
        lda #1
        sbc node_beta_low-1,x
        sta beta
        lda #0
        sbc node_beta_high-1,x
        sta beta+1
        jmp open_wide

; Quiescence drops a losing capture. Other nodes put it at the end of the losing ones, and what was
; there at the end of the list.
losing_capture:
        ldx ply
        lda node_flags,x
        and #QUIESCENT
        bne to_captures
        ldy #0
        lda (losing),y
        sta (end),y
        lda mv_from
        sta (losing),y
        .if STORAGE_MOVES >> 8 != 1
        .error "losing_capture takes the to byte for a page and some bytes further on"
        .endif
        ldy #<STORAGE_MOVES
        inc losing+1
        inc end+1
        lda (losing),y
        sta (end),y
        lda mv_code
        sta (losing),y
        dec losing+1
        dec end+1
        inc end
        bne 1f
        inc end+1
1:      inc losing
        bne 2f
        inc losing+1
2:      jsr save_losing
to_captures:
        jmp next_known

save_losing:
        ldx ply
        lda losing
        sta node_losing_low,x
        lda losing+1
        sta node_losing_high,x
        rts

; ---- the score of a node ----

no_move:
        lda #0x80                       ; the search may come back, and a pass has been here. No test
        sta seen                        ;   notices when this is missing: it takes stalemate after a failed pass
        lda checker
        bmi 1f
        txa                             ; mated: ply - 30000
        clc
        adc #0xD0
        ldy #0x0A
        bne 2f                          ; always
leave_draw:
1:      lda #0
        ldy #0x80
2:      sta value                       ; for the root
        sta node_best_low,x
        tya
        sta value+1
        sta node_best_high,x
        bne leave_node                  ; always

; The node has no more moves.
close_node:
        ldx ply
        lda node_best_high,x
        beq no_move
        lda node_flags,x
        and #RAISED
        ora #0x60                       ; exact, or a bound above
store:                                  ; A = bound, X = ply
        jsr table_store                 ; keeps X
; end and losing are again those of the ply before. A node that has been through open_moves must end
; here; others never changed them.
leave_node:
        txa
        beq root_ended
        lda start_low,x
        sta end
        lda start_high,x
        sta end+1
        lda node_losing_low-1,x
        sta losing
        lda node_losing_high-1,x
        sta losing+1
        sec
        lda #0
        sbc node_best_low,x
        sta value
        lda #0
        sbc node_best_high,x
        jmp 1f
root_ended:
        jmp root_done

; The checker of the ply before again. In: X = ply.
        .macro checker_back
        lda node_checker-1,x
        sta checker
        .endm

; The same if it is known not to be below beta: that is no better than alpha for the ply before. X need not be ply.
cut:
        ldx ply
        sec
        lda #0
        sbc value
        sta value
        lda #0
        sbc value+1
        sta value+1
        jmp not_above

; The node on the board has the score in value: what does it mean for the ply before?
returned:
        ldx ply
        beq root_ended
        sec
        lda #0
        sbc value
        sta value
        lda #0
        sbc value+1
1:      sta value+1
        lda node_alpha_low-1,x
        cmp value
        lda node_alpha_high-1,x
        sbc value+1
        bcc above
not_above:
        checker_back
        lda node_try-1,x
        bmi pass_back
        jsr unmake
        ldx ply
        lda node_best_low,x
        cmp value
        lda node_best_high,x
        sbc value+1
        bcs 1f
        lda value
        sta node_best_low,x
        lda value+1
        sta node_best_high,x
1:      txa
        beq 2f
go_on:                                  ; X = ply
        jmp next_known
pass_back:
        jsr unmake_null
        ldx ply
        bne go_on                       ; always
; If searched again, it lost what it had won: the best is the one before.
2:      lda node_move_from
        sta best_from
        lda node_move_to
        sta best_to
        lda node_alpha_low
        sta best_score
        lda node_alpha_high
        sta best_score+1
        bne go_on                       ; always

above:
        lda node_try-1,x
        beq raise
        bmi raise_pass
        and #REDUCED
        bne 3f
        lda value
        cmp node_beta_low-1,x
        lda value+1
        sbc node_beta_high-1,x
        bcs raise
        cpx #1                          ; better than the best so far: search it again for its score
        bne 2f
        jsr root_better
2:      lda #0
        .byte 0x2C                      ; BIT, to skip the next
3:      lda #NARROW
        sta node_try-1,x
        jsr count_node
        jmp open_child

raise_pass:                             ; checker is NONE already: a side in check does not pass
        jsr unmake_null
        ldx ply
        lda value                       ; a pass: its score, a mate perhaps, is not that of a move
        cmp node_beta_low,x
        lda value+1
        sbc node_beta_high,x
        bcc to_go_on
        lda node_beta_low,x
        sta node_best_low,x
        lda node_beta_high,x
        sta node_best_high,x
        jmp refuted
to_go_on:
        jmp go_on

raise:
        checker_back
        jsr unmake
        ldx ply
        lda undo_from,x
        sta node_move_from,x
        sta mv_from
        lda undo_to,x
        sta node_move_to,x
        sta mv_code
        and #0x77
        sta mv_to
        lda value
        sta node_alpha_low,x
        sta node_best_low,x
        lda value+1
        sta node_alpha_high,x
        sta node_best_high,x
        lda node_flags,x
        ora #RAISED
        sta node_flags,x
        txa
        bne 2f
        jsr root_better
2:      lda value
        cmp node_beta_low,x
        lda value+1
        sbc node_beta_high,x
        bcc to_go_on

; The move refutes the node: a quiet one is worth trying early elsewhere.
        lda node_depth,x
        beq refuted
        jsr is_quiet
        ldx ply
        bcc refuted
        lda node_depth,x
        jsr add_history
        ldx ply
        lda mv_from
        cmp killer_from,x
        bne 3f
        lda mv_code
        cmp killer_to,x
        beq refuted
3:      lda killer_from,x
        sta killer_from+MAX_PLY,x
        lda killer_to,x
        sta killer_to+MAX_PLY,x
        lda mv_from
        sta killer_from,x
        lda mv_code
        sta killer_to,x
refuted:
        lda #0xA0
        jmp store
search_end:

report_rest:
        lda best_to
        sta BEST+1
        lda best_score
        sta SCORE
        lda best_score+1
        eor #0x80
        sta SCORE+1
        ldx #0
        ldy #4
        sec
1:      lda nodes,x                     ; counts up to 0: see search_run
        adc NODES,x
        sta NODES_DONE,x
        inx
        dey
        bne 1b
        sty TROUBLE                     ; 0
        lda reached
        sta DEPTH_DONE
        rts

; ---- between searches ----

        .section .text.gap,"ax"         ; before the page of moves.s
; Forgets the last game. Out: table, history, other_search, with CLASSIC the pawn cache. Changes A, X.
search_clear:
        lda #0x20
        sta other_search
        lda #0
        tax
1:      sta history,x
        sta history+0x100,x
        sta history+0x200,x
        .if TT_KB == 12
        .irp page, 0,0x100,0x200,0x300,0x400,0x500
        sta table_bounds+\page,x
        .endr
        .elseif TT_KB
        sta table_first+0x300,x
        .endif
        .if TT_KB == 4
        sta table_second+0x300,x
        .endif
        .if CLASSIC
        sta cache,x
        .if CACHE_ENTRIES*8 != 0x100
        .error "the pawn cache is not a page and its last plane"
        .endif
        .endif
        inx
        bne 1b
        .if CLASSIC
        ldx #CACHE_ENTRIES
1:      dex
        sta cache_black,x
        bne 1b
        .endif
        rts
