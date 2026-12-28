; The host of the suites in caissa.6502: what a program that plays with the core has in its own memory. A routine for
; each call, the hook, a callback, texts of positions, and a notebook of the events.
;
; caissa.i has the numbers of the interface: caissa.inc of `make headers` with 0x for $. CAISSA_BASE, WORK, TT and ZP
; come from the Makefile. It lies at $0800, below the core in all three places.

        .include "caissa.i"

        .set ZP_SIZE, 89                ; what the core borrows of the zero page
        .set PATTERN, 0xA5              ; what the suites have there
        .set PLACES, 16                 ; how many events have room in the notebook, the first four of them with a note

        .set log, 0x0E00                ; 128 moves
        .set notes, 0x0F00              ; the parameter block as it was in each of the four, 64 bytes
        .set saved, 0xE000              ; a game on the disk, so to speak

        .text

; ---- the calls ----

; The jsr of sim6502 puts no return address on the stack, and takes the core's early returns for the last one. So a
; suite calls these, and tells it to stop at returned. What the last call left in the notebook is dropped.
returned:
        nop

        .macro call name
\name:  jsr new_page
        jsr caissa_\name
        jmp returned
        .endm

        .irp name, new_game,from_fen,from_board,play,back,go,hint,move_now,cancel,resign,draw,flag,targets,write_text,read_text,reset,ponder,reply
        call \name
        .endr
        .irp name, init,set_fen,set_board,make,take_back,legal,state,search,stop
        call \name
        .endr

; Keeps A, X, Y and the flags: some calls promise what becomes of them.
new_page:
        php
        pha
        lda #0
        sta count
        sta ticks
        sta ticks+1
        pla
        plp
        rts

; Plays the moves from line on, 2 bytes each, to a 0. Returns the status of the last.
play_line:
        ldx #0
1:      lda (0xFB,x)                    ; the core has not these two in any of the places
        beq 2f
        sta caissa_from
        jsr next_byte
        lda (0xFB,x)
        sta caissa_to
        jsr next_byte
        stx caissa_promotion
        jsr new_page
        jsr caissa_play
        sta answer
        ldx #0
        beq 1b                          ; always
2:      lda answer
        jmp returned
next_byte:
        inc 0xFB
        bne 1f
        inc 0xFC
1:      rts

; ---- the hook ----

; For the tick, and as callback of the bare core, too: there the zero page is the core's.
hook:   tax                             ; the event
        beq tick
        jsr note
        cpx act_on
        bne 1f
        jsr act
1:      rts

callback:
tick:   inc ticks
        bne 1f
        inc ticks+1
1:      lda act_on                      ; 0 is the tick
        ora ticks+1
        bne 2f
        lda ticks
        cmp act_at
        bne 2f
        jsr act
2:      ldx ticks                       ; a clock that goes on by one each time
        ldy ticks+1
        lda says                        ; 0: go on
        rts

; Gives the command of the suite, as a user in the middle of an event.
act:    jsr 1f
        sta answer
        rts
1:      jmp (act_with)

; For act_with: the host wants to hear no more.
deafen: lda #0
        sta caissa_hook+1
        rts

; X = the event. Writes it to events, and the block to notes, which begins a page. Is the zero page the host's?
note:   ldy count
        inc count
        cpy #PLACES
        bcs 9f
        txa
        sta events,y
        cpy #4
        bcs 5f
        tya
        lsr
        ror
        ror
        and #0xC0
        sta 2f+1
        ldy #63
1:      lda caissa_status,y
2:      sta notes,y
        dey
        bpl 1b
5:      ldy #ZP_SIZE-1
3:      lda ZP,y
        cmp #PATTERN
        beq 4f
        inc strange
4:      dey
        bpl 3b
9:      rts

; ---- memory ----

; Copies the block and the board to kept, so that a suite can say that nothing has changed.
keep:   lda CAISSA_BASE+0x3D            ; where the board is
        sta 2f+1
        lda CAISSA_BASE+0x3E
        sta 2f+2
        ldx #63
1:      lda caissa_status,x
        sta kept,x
        dex
        bpl 1b
        ldx #127
2:      lda 0xFFFF,x
        sta kept_board,x
        dex
        bpl 2b
        jmp returned

; Copies size bytes from source to target, all three written by the suite.
copy:   ldy #0
1:      .byte 0xB9                      ; LDA source,Y
source: .word 0
        .byte 0x99                      ; STA target,Y
target: .word 0
        iny
        bne 2f
        inc source+1
        inc target+1
        dec size+1
2:      cpy size
        bne 1b
        lda size+1
        bne 1b
        jmp returned
size:   .word 0

; ---- what suites and hook tell each other ----

act_on: .byte 0xFF                      ; the event in which the hook gives a command; $FF is none
act_at: .byte 1                         ; and which tick, if it is the tick
act_with:
        .word 0                         ; the command
answer: .byte 0xFF                      ; and what it returned
says:   .byte 0                         ; the hook's answer to each tick, or the callback's

count:  .byte 0                         ; events of the last call, without ticks
events: .fill PLACES, 1, 0xFF           ; their numbers
ticks:  .word 0                         ; how often tick or callback came
strange:
        .byte 0                         ; bytes in an event's zero page that were not the host's
kept:   .fill 64
kept_board:
        .fill 128

; Names for what the first events said: first_event, and first_text, first_from and the others in its note.
        .macro named which, place
        .set \which\()_event, events+\place
        .irp field, status,score,depth_done,game_state,count,side,result,why,piece,taken,taken_at,rook_from,rook_to,from,to,promotion,number,text
        .set \which\()_\field, notes+64*\place+caissa_\field-caissa_status
        .endr
        .endm
        named first, 0
        named second, 1
        named third, 2
        named fourth, 3

; ---- positions ----

nonsense:       .asciz "this is no position"
black_to_move:  .asciz "4k3/8/8/8/8/8/4P3/4K3 b - - 3 40"
capture:        .asciz "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2"
after_e4:       .asciz "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1"
two_knights:    .asciz "4k3/8/8/8/8/2N5/8/4K1N1 w - - 0 1"
castles:        .asciz "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"
castles_black:  .asciz "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 1"
en_passant:     .asciz "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2"
promotion:      .asciz "n3k3/1P6/8/8/8/8/8/4K3 w - - 0 1"
mate_in_one:    .asciz "6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1"
stalemate_next: .asciz "7k/8/8/6Q1/8/8/8/K7 w - - 0 1"
fifty_next:     .asciz "4k3/8/8/8/8/8/4P3/4K2R w - - 99 80"
last_pawn:      .asciz "4k3/8/8/8/8/8/4p3/4K3 w - - 0 1"
in_check:       .asciz "4k3/8/8/8/8/8/4r3/4K3 w - - 0 1"
mated:          .asciz "R5k1/5ppp/8/8/8/8/8/4K3 b - - 0 1"
stalemated:     .asciz "7k/5Q2/8/8/8/8/8/K7 b - - 0 1"
fifty:          .asciz "4k3/8/8/8/8/8/4P3/4K2R w - - 100 80"
bare_kings:     .asciz "4k3/8/8/8/8/8/8/4K3 w - - 0 1"

; That of en_passant as 70 bytes: 64 pieces from a8 on, White to move, no castling, d6, no half-moves, move 2.
as_bytes:
        .byte 0, 0, 0, 0, CAISSA_K+CAISSA_BLACK, 0, 0, 0
        .fill 16
        .byte 0, 0, 0, CAISSA_P+CAISSA_BLACK, CAISSA_P, 0, 0, 0
        .fill 24
        .byte 0, 0, 0, 0, CAISSA_K, 0, 0, 0
        .byte 0, 0, 0x53, 0
        .word 2

; ---- moves as text ----

        .irp move, e4,exd5
san_\move:
        .asciz "\move"
        .endr
san_check:      .asciz "b8=Q+"
san_capture:    .asciz "bxa8=N"
san_mate:       .asciz "Ra8#"
san_short:      .asciz "O-O"
san_long:       .asciz "O-O-O"
san_en_passant: .asciz "exd6"
long_promotion: .asciz "b7a8n"
capitals:       .asciz "B7A8N"
no_move:        .asciz "e2e9"

; Knights out and home, twice: the first position is there for the third time.
shuffle:
        .irp twice, 1,2
        .byte 0x06, 0x25, 0x76, 0x55, 0x25, 0x06, 0x55, 0x76
        .endr
        .byte 0
        .org returned + log - 0x0800    ; an error if all this reaches into the log
