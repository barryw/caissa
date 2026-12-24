; The network of model/eval_net.c: update, evaluation, setting up.
;
; A sum of the model is centre + 256 * high + low, high and low signed, centre a constant of the
; unit (gen_tables.c). low is a byte for each unit and ply: an update reads those of ply and
; writes those of ply + 1, so taking a move back costs nothing. A ply's bytes are not White's and
; Black's but those of the side to move there, acc_own, and of the other, acc_other. They change
; places with every move, so one update does for both sides: the first 8 bytes of a row belong
; to the side whose piece it is.
;
; high exists once, by unit as White (0 to 7) and Black (8 to 15) see the board. It changes
; about once in a move. Each change is an event, noted in acc_log for unmake.
; evaluate_net never reads it: the event patches the address from which evaluate_net takes the
; unit, to the row of the low bytes (high is 0), or to one that is always 127 or always
; -128. The patches, high, the rows and the log are one state. It lasts from one call to the
; next, and eval_reset sets up all of it; each host call that searches or plays a move begins
; with that, so nothing here has to outlive a host call.
;
; Accumulators exist for PLIES plies, and the log has an end. A move that would go beyond
; either sets up the last ply from the lists instead, slowly, and so does its unmake. log_top
; is DEEP from then on, until the move that began it is taken back.
;
; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In.

        .include "layout.inc"
        .include "constants.inc"

        .set LAST, PLIES-1

        .set score_high, scratch
        .set WAS_UP, 0x80               ; in acc_log, with the unit

        .text
        .globl update_quiet, update_capture, update_deep, undo_events, leave_deep
        .globl swap_views, pass_views, eval_reset, evaluate_net, evaluate_ply
        .globl evaluate_white, white_end, evaluate_black, black_end

; ---- update ----

; update_quiet and update_capture are the ends of make: they write the accumulators of ply + 1
; and pass the turn.
; In:  X = ply; to_row, from_row, and cap_row, cap_row_2 for a capture; the board, the lists
;      and undo arrays after the move.
; Out: ply and side; carry clear. Changes A, X, Y, V, kept, and for a new ply below PLIES
;      nothing else but the state of the evaluation.

; Goes to update_deep if there is no room. What happens out of line in the units \near stands
; where a branch is taken anyway.
        .macro room kind, near:vararg
        cpx #LAST
        bcs 1f
        lda log_top
        bpl 2f
1:      jmp update_deep
        .irp u, \near
        unit_events \kind, \u
        .endr
2:      sta log_base,x
        ldy #0
        .endm

        .macro next_ply
        inc ply
        lda side
        eor #BLACK
        sta side
        clc
        rts
        .endm

; A unit: low of ply + the new square's weight - the old one's - the captured piece's. The
; weights come first, for their sum is small, so that low overflows less often. WIDE_ units
; are those where the difference of two squares can overflow (gen_tables.c looks).
        .macro unit kind, u
        .if \u < 8
        .set unit_from, acc_own+PLIES*\u
        .set unit_to, acc_other+PLIES*\u+1
        .else
        .set unit_from, acc_other+PLIES*(\u-8)
        .set unit_to, acc_own+PLIES*(\u-8)+1
        .endif
        lda (to_row),y
        sec
        sbc (from_row),y
        .if WIDE_\u
        bvs \kind\()_wide_\u
\kind\()_wide_back_\u:
        .endif
        .ifc \kind,capture
        sec
        .if \u < 8
        sbc (cap_row),y
        .else
        sbc (cap_row_2),y
        .endif
        bvs capture_over_\u
capture_over_back_\u:
        .endif
        clc
        adc unit_from,x
        sta unit_to,x
        .ifc \kind\()\u,quiet7
        bvc quiet_event_back_7          ; no other place is near enough
        jsr event
        .else
        bvs \kind\()_event_\u
        .endif
\kind\()_event_back_\u:
        .if \u < 15
        iny
        .endif
        .endm

; Out of line, so that a unit without an event takes no branch. What event leaves in N and
; the carry is known, which saves a JMP.
        .macro unit_events kind, u
\kind\()_event_\u:
        jsr event
        bpl \kind\()_event_back_\u      ; always
        .if WIDE_\u
\kind\()_wide_\u:
        jsr event_keep
        bcc \kind\()_wide_back_\u       ; always
        .endif
        .ifc \kind,capture
capture_over_\u:
        jsr event_keep
        bcc capture_over_back_\u        ; always
        .endif
        .endm

update_quiet:
        room quiet, 0,1,2,3,4,5,6
        .irp u, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        unit quiet, \u
        .endr
        next_ply
        .irp u, 8,9,10,11,12,13,14,15
        unit_events quiet, \u
        .endr

; V set says that high changes: down if N is clear, up if it is set, for then a sum over 127
; became negative.
; In:  Y = the unit in a row, X = ply, N. Out: N clear. Keeps X, Y; changes A.
event:
        bmi 1f
        tya
        eor side                        ; the unit as White's and Black's
        tax
        ldy log_top
        sta acc_log-LOG_START,y
        inc log_top
        dec acc_high,x
        bvs 2f                          ; always
1:      tya
        eor side
        tax
        ora #WAS_UP
        ldy log_top
        sta acc_log-LOG_START,y
        inc log_top
        inc acc_high,x
; Now evaluate_net must find the unit elsewhere. Z and N are those of high, X the unit.
        .macro patch_unit
        beq own_\@
        bmi below_\@
        lda #OUT_ABOVE
        bne set_\@                      ; always
below_\@:
        lda #OUT_BELOW
        bne set_\@                      ; always
own_\@:
        lda UNIT_ROW,x
set_\@:
        ldy PATCH,x
        sta evaluate_white,y
        sta evaluate_black,y
        .endm
2:      patch_unit
        txa
        eor side
        ldx ply
        tay
        rts

; The same in the middle of a unit. Keeps A, X, Y. Out: carry clear.
event_keep:
        sta kept
        jsr event
        lda kept
        clc
        rts

update_capture:
        room capture, 0,1,2,3
        .irp u, 0,1,2,3,4,5,6,7
        unit capture, \u
        .endr
        jmp 1f
        .irp u, 4,5,6,7,8,9,10
        unit_events capture, \u
        .endr
1:
        .irp u, 8,9,10,11,12,13,14,15
        unit capture, \u
        .endr
        next_ply
        .irp u, 11,12,13,14,15
        unit_events capture, \u
        .endr

; A move for which there is no room.
update_deep:
        lda log_top
        cmp #DEEP
        beq 1f
        sta log_base,x                  ; it is the first, so X < PLIES
        stx deep_from
        lda #DEEP
        sta log_top
1:      jsr next_position
        jsr rebuild
        clc
        rts

next_position:
        next_ply

; ---- taking back ----

; The events of the move being taken back, the last first; a part of unmake, which goes on at
; unmake_board. In: X = ply, now that of before the move; there is an event. Keeps X.
undo_events:
        dec log_top
        ldy log_top
        lda acc_log-LOG_START,y
        bmi 1f
        tax
        inc acc_high,x
        jmp 2f
1:      and #0x0F
        tax
        dec acc_high,x
2:      patch_unit
        ldx ply
        lda log_top
        cmp log_base,x
        bne undo_events
        jmp unmake_board

; After the unmake of a move made while log_top was DEEP. In: the position before it.
leave_deep:
        ldx ply
        cpx deep_from
        bne rebuild
        lda log_base,x
        sta log_top
        jmp rebuild

; ---- passing ----

; The accumulators of ply X with the views exchanged become those of ply Y.
swap_views:
        lda acc_own,x
        sta acc_other,y
        lda acc_other,x
        sta acc_own,y
        tya
        clc
        adc #PLIES
        tay
        txa
        adc #PLIES                      ; no sum here goes over 255
        tax
        cpx #OUT_ABOVE
        bcc swap_views
        rts

; The end of make_null.
pass_views:
        ldx ply
        cpx #LAST
        bcs 1f
        lda log_top
        cmp #DEEP
        bne 2f
1:      jmp update_deep
2:      txa
        tay
        iny
        jsr swap_views
        jmp next_position

; ---- setting up ----

        .set column, scratch            ; of the ply in the rows of low bytes
        .set entry, scratch+1           ; in the lists
        .set colour, scratch+2
        .set view, scratch+4

; Sets up the evaluation of a position from its lists, at ply 0 or later.
; In: ply, side, lists. Out: all of its state. Changes A, X, Y, V, scratch.
eval_reset:
        ldx #PLIES-1
1:      lda #0x7F
        sta acc_own+OUT_ABOVE,x
        sta acc_other+OUT_ABOVE,x
        lda #0x80
        sta acc_own+OUT_BELOW,x
        sta acc_other+OUT_BELOW,x
        dex
        bpl 1b
        lda #LOG_START
        sta log_top
rebuild:                                ; for the ply on the board, or in the last column
        lda #0xA6                       ; LDX ply
        ldy #ply
        ldx ply
        cpx #PLIES
        bcc 1f
        lda #0xA2                       ; LDX #LAST
        ldy #LAST
        ldx #LAST
1:      sta evaluate_ply
        sty evaluate_ply+1
        stx column
        ldy #0
2:      lda BIAS_LOW,y
        sta acc_own,x
        sta acc_other,x
        lda BIAS_HIGH,y
        sta acc_high,y
        sta acc_high+8,y
        txa
        clc
        adc #PLIES
        tax
        iny
        cpy #8
        bne 2b

        ldx #0
3:      stx entry
        lda list_sq,x
        bmi 5f                          ; captured or unused
        lda list_piece,x
        beq 6f                          ; the end of a list
        pha
        and #BLACK
        sta colour
        ora list_sq,x
        tay
        pla
        and #7
        ldx #pointer
        jsr set_row
        lda colour                      ; the row's first half is for its own side
        eor side
        tay
        ldx column
4:      lda side
        sta view
        lda (pointer),y
        clc
        adc acc_own,x
        sta acc_own,x
        jsr rebuild_high
        jsr other_half
        lda (pointer),y
        clc
        adc acc_other,x
        sta acc_other,x
        jsr rebuild_high
        jsr other_half
        iny
        txa
        clc
        adc #PLIES
        tax
        cpx #OUT_ABOVE
        bcc 4b
5:      ldx entry
        inx
        bne 3b                          ; always
6:      ldx #BLACK_LIST
        cpx entry
        bcs 3b                          ; that was White's

        ldx #15
7:      lda acc_high,x
        patch_unit
        dex
        bpl 7b
        rts

rebuild_high:                           ; V and N as in event; Y = place in the row
        bvc 1f
        stx kept
        sta view+1
        tya
        and #7
        ora view
        tax
        lda view+1
        bmi 2f
        dec acc_high,x
        ldx kept
        rts
2:      inc acc_high,x
        ldx kept
1:      rts

other_half:
        tya
        eor #8
        tay
        lda view
        eor #BLACK
        sta view
        rts

; ---- evaluation ----

; What the network says of the position, for the side to move.
; In:  ply, side, the state of the evaluation. Out: A = score, low byte; X = high byte.
;      Changes Y, V, 1 byte of scratch.
;
; A unit counts for its own side with one sign and for the other side with the opposite one
; (gen_tables.c looks). So the code exists twice, for each side to move, with the units in the
; same order and additions where the other has subtractions; an event then patches the same
; place in both. The carry stays clear while terms are added and set while they are subtracted.
;
; Patched: the low byte of each unit's LDY, and the LDX here, by eval_reset, event,
; undo_events and leave_deep: see the head of this file.
evaluate_net:
evaluate_ply:
        ldx ply
        lda side
        beq evaluate_white
        jmp evaluate_black

        .macro term copy, view, u, own
        .if \own
        .set term_row, acc_own+PLIES*\u
        .else
        .set term_row, acc_other+PLIES*\u
        .endif
\copy\()_\view\()_\u:
        ldy term_row,x
        .if WHOLE_\u == 0
        bmi 1f                          ; a sum below 0 counts as 0
        .endif
        .if \own != NEGATIVE_\u
        .if \own
        adc PRODUCT_0_\u,y
        .else
        adc PRODUCT_1_\u,y
        .endif
        bcc 1f
        inc score_high
        clc
        .else
        .if \own
        sbc PRODUCT_0_\u,y
        .else
        sbc PRODUCT_1_\u,y
        .endif
        bcs 1f
        dec score_high
        sec
        .endif
1:
        .endm

; The units that are added if White is to move, or the others.
        .macro terms copy, added, own_view
        .irp u, 0,1,2,3,4,5,6,7
        .if NEGATIVE_\u != \added
        term \copy, 0, \u, 1-\own_view
        .else
        term \copy, 1, \u, \own_view
        .endif
        .endr
        .endm

evaluate_white:
        lda #>OUTPUT_BIAS
        sta score_high
        lda #<OUTPUT_BIAS
        clc
        terms white, 1, 0
        sec
        terms white, 0, 0
        ldx score_high
        rts
white_end:

evaluate_black:
        lda #>OUTPUT_BIAS
        sta score_high
        lda #<OUTPUT_BIAS
        sec
        terms black, 1, 1
        clc
        terms black, 0, 1
        ldx score_high
        rts
black_end:

; By unit as White (0 to 7) and Black see the board: where its address is in both copies, and
; the low byte of its own row.
PATCH:
        .irp view, 0,1
        .irp u, 0,1,2,3,4,5,6,7
        .byte white_\view\()_\u+1-evaluate_white
        .endr
        .endr
UNIT_ROW:
        .irp u, 0,1,2,3,4,5,6,7, 0,1,2,3,4,5,6,7
        .byte PLIES*\u
        .endr
