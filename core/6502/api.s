; What a host sees: the jump table, who this is, the parameter block, and the calls behind them.
;
; A host fills in the parameter block (PARAMETERS, see layout.inc), does a JSR to an entry of the jump
; table and reads the answer there. For every call:
;  - A, X and Y hold anything on return; the flags are as they were, D may be set, and I is never touched;
;  - the core's zero page is the host's again on return. While the call runs it is the core's, for an
;    interrupt and for the callback too: they must leave it alone. zp_exchange has the other's bytes;
;  - it takes at most 48 bytes of stack, its return address included, and what the callback takes for itself;
;  - STATUS says how it went; while the call runs STATUS means nothing.
; Only stop may be called while another call runs, and the parameter block is to be left alone until then.
; A search that is not made (status 4 or 5) leaves the other answers as they were.
;
; The callback, if its address has a high byte, is called by JSR when a search begins and then at least
; every 50,000 cycles. It may change A, X, Y and all flags but I. D is clear when it is called. It returns
;   A = 0, or anything else to end the search;
;   X, Y = the time in jiffies, low and high byte, wherever that began: wanted only if JIFFIES is set.
;
; Patched operand, written by each search before it is used: the low byte of the address at look, in
; search.s.
;
; The file has two parts: what fills the page of the header, and the rest, behind the tables.

        .include "layout.inc"

        .globl header_end, enter, leave, stop, poll, any_nodes, stop_cleared, LETTERS, SPARE

        .section .text.front,"ax"

; ---- the jump table, at BASE ----

header:
        jmp init
        jmp set_fen
        jmp not_yet                     ; set_board
        jmp make_move
        jmp not_yet                     ; take_back
        jmp not_yet                     ; legal
        jmp not_yet                     ; state
        jmp search
        jmp stop

; Ends the search that runs, or the next one if none does. For an interrupt or the callback, at any moment:
; one instruction sets the flag. Changes C, N and Z.
stop:
        sec
        ror STOPPED
        rts

        .if . - header != 0x20
        .error "the name must be at BASE+$20"
        .endif
name:   .ascii "CAISSA"
        .byte 1                         ; version of this interface
        .word WORK, TT
        .byte 4*TT_KB, ZP
        .word eval_end-BASE             ; length of the image

; Room before the parameter block for two tables of fen.s, by type of piece.
SPARE:                                  ; those a side has at first, at 0 its pawns
        .byte 8, 0, 2, 2, 2, 1, 1, 0
LETTERS:
        .ascii "PNBRQK"

        .fill PARAMETERS-BASE-(. - header)
        .fill 64                        ; the parameter block
header_end:

; ---- to and from the core ----

; A call begins with PHP, before any flag changes, and a JSR to one of these; it ends at leave. enter_game
; goes there itself if there is no position. It clears the stop flag, for the call may be a search.
enter_game:
        jsr enter
        lda VALID
        bne left
        sta STOPPED
        pla
        pla
        lda #NO_POSITION
leave:                                  ; A = the status
        sta STATUS
        jsr exchange
        plp
left:   rts

enter:  cld
; The core's zero page for the host's, or back. Changes A, X, Y, N, Z.
exchange:
        ldx #zp_end-ZP-1
1:      lda ZP,x
        ldy zp_exchange,x
        sta zp_exchange,x
        sty ZP,x
        dex
        bpl 1b
        rts

; ---- the host's say during a search ----

; Has the search to end? Asks the callback, if there is one, and looks at the time.
; Out: Z clear = yes; X = ply. Changes A, Y, C, V.
poll:
        lda CALLBACK+1
        beq 1f
        jsr ask
        lda JIFFIES
        ora JIFFIES+1
        beq 1f
        txa
        sec
        sbc started
        tax
        tya
        sbc started+1
        cpx JIFFIES
        sbc JIFFIES+1
        bcc 1f
        jsr stop
1:      ldx ply
        lda STOPPED
        rts

; Out: X, Y = the time. Changes A and the flags.
ask:    jsr 1f
        cld
        cmp #1
        bcc 2f
        sta STOPPED
2:      rts
1:      jmp (CALLBACK)

; ---- the calls ----

        .section .host,"ax"

; Plays MOVE in the game, if it is legal.
make_move:
        php
        jsr enter_game
        jsr eval_reset
        lda MOVE
        sta mv_from
        lda MOVE+1
        sta mv_code
        jsr move_pseudo_legal
        bcc 1f
        jsr in_check
        sta checker
        jsr move_legal
        bcc 1f
        jsr commit
        lda #DONE
        beq leave_far                   ; always
1:      lda #BAD_MOVE
leave_far:
        jmp leave

; set_board, take_back, legal and state are still to be written. They do nothing.
not_yet:
        php
        jsr enter_game
        lda #NOT_YET
        bne leave_far                   ; always

; Searches the position. The stop flag is cleared as late as can be: what sets it before then
; meant this search, and must not end the next one.
search:
        php
        jsr enter_game
        lda CALLBACK+1
        beq 1f
        jsr ask
        stx started
        sty started+1
        ldx #<name                      ; a byte that is not 0: look goes to poll every time
        bne 3f                          ; always
1:      jsr any_nodes
        ora DEPTH
        beq 2f
        lda JIFFIES
        ora JIFFIES+1
        beq 4f
2:      lda #NO_LIMIT
        bne search_ends                 ; always
4:      ldx #<STOPPED
3:      stx look+1
        jsr search_run
        lda best_score+1
        eor #0x80
        sta best_score+1
        ldx #8                          ; best_, nodes and reached are in the order of the block
5:      lda best_from,x
        sta BEST,x
        dex
        bpl 5b
        lda #DONE
search_ends:
        sta STATUS
        jsr exchange
        lda #0
        sta STOPPED
stop_cleared:
        plp
        rts

        .text                           ; the last before JOINED's page, which it helps to fill
; Out: A = 0, and Z set, if NODES is 0. Changes nothing else.
any_nodes:
        lda NODES
        ora NODES+1
        ora NODES+2
        ora NODES+3
        rts
