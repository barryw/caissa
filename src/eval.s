; The network of model/eval_curve.c: update, evaluation, setting up.
;
; A sum of the model is 256 * high + low, high and low signed. low is a byte for each unit and
; ply: an update reads those of ply and writes those of ply + 1, so taking a move back costs
; nothing. A ply's bytes are not White's and
; Black's but those of the side to move there, acc_own, and of the other, acc_other. They change
; places with every move, so one update does for both sides: the first 8 bytes of a row belong
; to the side whose piece it is.
;
; Here a sum is the model's less CENTRE_, a number for each unit; the tables RESPONSE_ take that
; into account, and so does the bias that eval_reset begins with.
;
; high exists once, by unit as White (0 to 7) and Black (8 to 15) see the board. It changes
; about once in a move. Each change is an event, noted in acc_log for unmake.
; evaluate_net never reads it: the event patches the address from which evaluate_net takes the
; unit, to the row of the low bytes (high is 0), or to one that is always 127 or always
; -128. The patches, high, the rows and the log are one state. It lasts from one call to the
; next, and eval_reset sets up all of it; each host call that searches or plays a move begins
; with that, so nothing here has to outlive a host call. Without it a move played in the game goes
; wrong: log_top has no value of its own after a load, and says where events are written. Below
; LOG_START that is before acc_log, up to undo_ep, which make reads later.
;
; A side sees the files of the board exchanged if its king was on a to d when eval_reset last ran.
; A king that moves later changes nothing. For a piece's own side the view is in ROW_LOW, the low
; bytes of the rows' addresses, a table that eval_reset writes over the one of the image; other_half, to
; be exchanged with that byte, gives the half of the row that is for the other side, as that one sees it.
;
; Low bytes are kept for plies below DEEP_PLY, and the log has an end. A move or pass that would
; go beyond either makes the position deep: log_top is DEEP until that move is taken back, and
; deep_from is the ply it was made at. While the position is deep:
;  - high, the patches, the log up to log_base[deep_from] and the low bytes of the plies up to
;    deep_from are those of the position at ply deep_from. Nothing writes them, so what make,
;    unmake and the passes do is only to count plies, and the one that takes the move at
;    deep_from back finds everything as it was: it takes log_top from log_base again.
;  - evaluate_net begins with a jump to evaluate_deep, another patch. That sets up the
;    evaluation from the lists in the last column of the low bytes, which no other ply uses,
;    and puts high and the patches back after it, from the stack. It leaves nothing for the
;    next call, so an evaluation in a deep position is always slow.

; No routine changes I or D, and D must be clear. Registers and flags hold anything on entry
; unless named under In.

        .include "layout.inc"
        .include "constants.inc"

        .set LAST, PLIES-1              ; the column of evaluate_deep

        .set score_high, scratch
        .set WAS_UP, 0x80               ; in acc_log, with the unit

        .text
        .globl update_quiet, update_capture, update_deep, undo_events, leave_deep
        .globl event, pass_views, eval_reset, evaluate, evaluate_net, evaluate_ply
        .globl evaluate_white, evaluate_black

; ---- update ----

; update_quiet and update_capture are the ends of make: they write the accumulators of ply + 1
; and pass the turn.
; In:  X = ply; to_row, from_row, to_row_2, from_row_2, and cap_row, cap_row_2 for a capture;
;      the board, the lists and undo arrays after the move.
; Units 0 to 7 are those of the side that moves, 8 to 15 those of the other. They take turns, so
; that two of them share Y.
; Out: ply and side; carry clear. Changes A, X, Y, V, kept, and the state of the evaluation.

; Goes to update_deep if there is no room. What happens out of line in the units \near stands
; where a branch is taken anyway.
        .macro room kind, near:vararg
        cpx #DEEP_PLY-1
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

; A unit: low of ply + the new square's weight - the old one's - the captured piece's. The
; weights come first, for their sum is small, so that low overflows less often. WIDE_ units
; are those where the difference of two squares can overflow (gen_tables.c looks).
        .macro unit kind, u
        .if \u < 8
        .set unit_from, acc_own+PLIES*\u
        .set unit_to, acc_other+PLIES*\u+1
        lda (to_row),y
        sec
        sbc (from_row),y
        .else
        .set unit_from, acc_other+PLIES*(\u-8)
        .set unit_to, acc_own+PLIES*(\u-8)+1
        lda (to_row_2),y
        sec
        sbc (from_row_2),y
        .endif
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
        .ifc \kind\()\u,quiet11
        bvc quiet_event_back_11         ; no other place is near enough
        jsr event_other
        .else
        bvs \kind\()_event_\u
        .endif
\kind\()_event_back_\u:
        .if \u >= 8 && \u < 15
        iny
        .endif
        .endm

; Out of line, so that a unit without an event takes no branch. What event leaves in N and
; the carry is known, which saves a JMP.
        .macro unit_events kind, u
\kind\()_event_\u:
        .if \u < 8
        jsr event
        .else
        jsr event_other
        .endif
        bpl \kind\()_event_back_\u      ; always
        .if WIDE_\u
\kind\()_wide_\u:
        .if \u < 8
        jsr event_keep
        .else
        jsr event_keep_other
        .endif
        bcc \kind\()_wide_back_\u       ; always
        .endif
        .ifc \kind,capture
capture_over_\u:
        .if \u < 8
        jsr event_keep
        .else
        jsr event_keep_other
        .endif
        bcc capture_over_back_\u        ; always
        .endif
        .endm

update_quiet:
        room quiet, 0,8,1,9,2,10,3
        .irp u, 0,8,1,9,2,10,3,11,4,12,5,13,6,14,7,15
        unit quiet, \u
        .endr
        next_ply
        .irp u, 4,12,5,13,6,14,7,15
        unit_events quiet, \u
        .endr

; V set says that high changes: down if N is clear, up if it is set, for then a sum over 127
; became negative.
; In:  Y = the unit, for the other side less 8, V set, N; side as before the move. Out: X = ply,
;      N clear. Keeps Y; changes A.
event_other:
        bmi 3f
        tya
        ora #BLACK
        bne 4f                          ; always
3:      tya
        ora #BLACK
        bne 5f                          ; always
event:
        bmi 1f
        tya
4:      eor side                        ; the unit as White's and Black's
        tax
        ldy log_top
        sta acc_log-LOG_START,y
        inc log_top
        dec acc_high,x
        bvs 2f                          ; always
1:      tya
5:      eor side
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
        and #7
        ldx ply
        tay
        rts

; The same in the middle of a unit. Keeps A, X, Y. Out: carry clear.
event_keep_other:
        sta kept
        jsr event_other
        bpl 1f                          ; always
event_keep:
        sta kept
        jsr event
1:      lda kept
        clc
        rts

update_capture:
        room capture, 0,8,1,9
        .irp u, 0,8,1,9,2,10,3,11
        unit capture, \u
        .endr
        jmp 1f
        .irp u, 2,10,3,11,4,12,5
        unit_events capture, \u
        .endr
1:
        .irp u, 4,12,5,13,6,14,7,15
        unit capture, \u
        .endr
        next_ply
        .irp u, 13,6,14,7,15
        unit_events capture, \u
        .endr

; The end of a move or pass that makes the position deep, or is made in a deep one. In: X = ply.
update_deep:
        lda log_top
        cmp #DEEP
        beq next_position
        sta log_base,x                  ; it is the first, so X < DEEP_PLY
        stx deep_from
        lda #DEEP
        sta log_top
        lda #0x4C                       ; JMP evaluate_deep over LDX ply, LDA side
        sta evaluate_ply
        lda #<evaluate_deep
        sta evaluate_ply+1
        lda #>evaluate_deep
        sta evaluate_ply+2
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

; A part of the unmakes in a deep position. In: X = ply, now that of before the move. Keeps X.
leave_deep:
        cpx deep_from
        bne still_deep
        lda log_base,x
        sta log_top
evaluate_known:                         ; evaluate_net has what it needs
        lda #0xA6                       ; LDX ply
        sta evaluate_ply
        lda #ply
        sta evaluate_ply+1
        lda #0xA5                       ; the first byte of LDA side
        sta evaluate_ply+2
still_deep:
        rts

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
        cpx #DEEP_PLY-1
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
        .set view, scratch+4            ; the side whose units are added to
        .set score, scratch+4           ; 2 bytes
        .set views, scratch             ; White's, and at BLACK his

; Adds half a row to one page of low bytes. The carry is clear.
        .macro half page
        ldx column
        ldy #0
half_\@:
        lda (pointer),y
        adc \page,x
        sta \page,x
        bvc kept_\@
        jsr rebuild_high
kept_\@:
        iny
        txa
        sbx #(-PLIES)&0xFF              ; X + PLIES, and the carry clear
        bpl half_\@                       ; 8 rows, up to 0x80
        .endm

; 0 if the king on square A is on e to h, else 0x70.
        .macro view_of_king
        and #4
        clc
        adc #-4&0xFF                    ; 0 or 0xFC
        and #0x70
        .endm

; Sets up the evaluation of a position from its lists, and first how its kings make the sides see
; it. For ply 0 only: the plies of a search lead back to accumulators and a log that this does not
; know.
; In: ply = 0, side, lists. Out: all of its state. Changes A, X, Y, V, scratch.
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
        lda list_sq                     ; the king is the first in a list
        view_of_king
        sta views
        lda list_sq+BLACK_LIST
        view_of_king
        sta views+BLACK
        eor views
        ora #BLACK
        sta other_half
        ldx #0x1F
2:      txa                             ; ROW_LOW: the file in bits 4 to 6, and in bit 7 the lowest of the
        and #BLACK                      ;   rank as the piece's side sees it
        tay
        txa
        asl
        asl
        asl
        and #0x80
        sta kept
        txa
        asl
        asl
        asl
        asl
        eor kept
        eor views,y
        .irp ranks, 0,0x20,0x40,0x60
        sta ROW_LOW+\ranks,x
        .endr
        dex
        bpl 2b
        jsr evaluate_known
        ldx #0

; The accumulators from the lists: low bytes in column X, high and the patches.
rebuild:
        stx column
        ldy #0
1:      lda BIAS_LOW,y
        sta acc_own,x
        sta acc_other,x
        lda BIAS_HIGH,y
        sta acc_high,y
        sta acc_high+8,y
        txa
        sbx #(-PLIES)&0xFF              ; X + PLIES
        iny
        cpy #8
        bne 1b

        ldx #0
2:      stx entry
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
        jsr set_row                     ; clears the carry, which SBX does too
        lda side
        sta view
        eor colour
        beq 7f                          ; the row's first half is for the side of the piece
        lda pointer
        eor other_half
        sta pointer
7:
        half acc_own
        lda pointer
        eor other_half
        sta pointer
        lda view
        eor #BLACK
        sta view
        half acc_other
5:      ldx entry
        inx
        bne 2b                          ; always
6:      ldx #BLACK_LIST
        cpx entry
        bcs 2b                          ; that was White's

patch_all:                              ; by all of high
        ldx #15
1:      lda acc_high,x
        patch_unit
        dex
        bpl 1b
        rts

rebuild_high:                           ; N as in event; Y = the unit. Keeps X, Y
        stx kept
        bmi 1f
        tya
        ora view
        tax
        dec acc_high,x
        ldx kept
        rts
1:      tya
        ora view
        tax
        inc acc_high,x
        ldx kept
        rts

; ---- evaluation ----

; What the search takes for the score of a position: the network's, but against a bare king that of
; evaluate_bare. In and Out as evaluate_net, but it may change all of scratch.
1:      jmp evaluate_bare
evaluate:
        lda others
        beq 1b
        lda others+1
        beq 1b                          ; else on into evaluate_net

; What the network says of the position, for the side to move.
; In:  ply, side, the state of the evaluation. Out: A = score + 0x8000, low byte; X = high byte.
;      Changes Y, V, 1 byte of scratch.
;
; A unit counts for its own side with one sign and for the other side with the opposite one
; (gen_tables.c looks). So the code exists twice, for each side to move, with the units in the
; same order and additions where the other has subtractions; an event then patches the same
; place in both. The order is the one, found by trial, where score_high changes least.
;
; A + C is the sum so far: an addition leaves the carry clear and a subtraction leaves it set, so
; the next one, whichever it is, is right without CLC or SEC. Only the ends have to allow for it.
;
; In a deep position evaluate_deep does the work. It takes up to 22,600 cycles, not 250, all of
; scratch and 22 bytes of the stack.
;
; Patched: the low byte of each unit's LDY by eval_reset, event, undo_events and evaluate_deep;
; the first 3 bytes by update_deep, leave_deep and eval_reset: see the head of this file.
evaluate_net:
evaluate_ply:
        ldx ply
        lda side
        beq evaluate_white
        jmp evaluate_black

evaluate_deep:
        ldx #15
1:      lda acc_high,x
        pha
        dex
        bpl 1b
        ldx #LAST
        jsr rebuild
        ldx #LAST
        lda side
        beq 2f
        jsr evaluate_black
        jmp 3f
2:      jsr evaluate_white
3:      sta score
        stx score+1
        ldx #0
4:      pla
        sta acc_high,x
        inx
        cpx #16
        bne 4b
        jsr patch_all
        lda score
        ldx score+1
        rts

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
        .if \own != NEGATIVE_\u         ; NEGATIVE_: counts against its own side
        adc RESPONSE_\u,y
        bcc 1f
        inc score_high
        clc
        .else
        sbc RESPONSE_\u,y
        bcs 1f
        dec score_high
        sec
        .endif
1:
        .endm

; Units as White sees the board (0) and as Black does, whose own are those of view black.
        .macro terms copy, black
        term \copy, 1, 5, \black
        term \copy, 0, 3, 1-\black
        term \copy, 0, 7, 1-\black
        term \copy, 1, 6, \black
        term \copy, 0, 2, 1-\black
        term \copy, 0, 6, 1-\black
        term \copy, 0, 0, 1-\black
        term \copy, 1, 2, \black
        term \copy, 1, 4, \black
        term \copy, 1, 3, \black
        term \copy, 1, 1, \black
        term \copy, 0, 4, 1-\black
        term \copy, 1, 0, \black
        term \copy, 1, 7, \black
        term \copy, 0, 5, 1-\black
        term \copy, 0, 1, 1-\black
        .endm

        .if NEGATIVE_5 != 1 || NEGATIVE_1 != 1
        .error "the first and the last term have other signs: the carry at the ends is wrong"
        .endif
evaluate_white:                         ; begins with an addition, ends with a subtraction
        lda #>(OUTPUT_BIAS+1)
        sta score_high
        lda #<(OUTPUT_BIAS+1)
        clc
        terms white, 0
        ldx score_high
        rts
white_end:

evaluate_black:                         ; the other way round
        lda #>(OUTPUT_BIAS-1)
        sta score_high
        lda #<(OUTPUT_BIAS-1)
        sec
        terms black, 1
        ldx score_high
        rts
black_end:
        .if white_end-evaluate_white != black_end-evaluate_black || white_end-evaluate_white > 255
        .error "an event patches both copies of the evaluation at the same offset"
        .endif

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
