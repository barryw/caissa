; Addresses of the 6502 core: zero page and working memory. Every source includes this.
;
; The Makefile sets BASE, WORK, TT, TT_KB, ZP, BOOK and STORAGE_MOVES. link.ld places code
; and tables and checks the limits of the regions; those of zero page and working memory are
; checked here. Numbers are written 0x12: llvm-mc takes $12 for a symbol.
;
; Bytes as in the model unless noted. A square is 0x88, a piece its type plus 8 for black.

        .set NONE, 0xFF
        .set PAWN, 1
        .set KNIGHT, 2
        .set BISHOP, 3
        .set ROOK, 4
        .set QUEEN, 5
        .set KING, 6
        .set BLACK, 8

; ---- zero page ----

        .macro zp name, size
        .set \name, zp_next
        .set zp_next, zp_next+\size
        .endm

        .set zp_next, ZP
        zp acc_low, 16          ; accumulators: 8 units as White sees the board, 8 as Black;
        zp acc_high, 16         ;   sum = 256 * high + low, both signed
        zp eval_scratch, 5
        zp hash, 4
        zp side, 1              ; to move: 0 White, 8 Black
        zp castle, 1
        zp ep, 1                ; NONE unless an en passant capture is legal now: move_legal
                                ;   relies on that, so set it only after testing one
        zp halfmove, 1
        zp reversible, 1
        zp game_history, 1
        zp ply, 1
        zp others, 2            ; pieces besides the king, White's and Black's
; (king_x),y with Y = square is JOINED for the way from that king to the square. The low byte
; is <JOINED_CENTRE - king's square, so a king's move writes just that byte.
        zp king_w, 2
        zp king_b, 2
; NONE when the side to move is not in check, else the square of the piece that gives it.
; Its own king's square stands for two pieces giving check.
        zp checker, 1
; The move in hand. in_check_after wants it as make leaves it: see attack.s.
        zp mv_from, 1
        zp mv_to, 1             ; the square alone
        zp mv_code, 1           ; the move's high byte: mv_to and the promotion bits
        zp mv_piece, 1
        zp mv_cap_sq, 1
        zp mv_cap_slot, 1
        zp end, 2               ; where the next move goes: its address in storage_from
        zp storage_ptr, 6
        zp table_ptr, 4
        zp nodes, 4
        zp dispatch, 2
        zp poll, 1
        zp scratch, 16          ; attacks, generation, exchanges; no value outlives a routine
; end of zero page
        .set zp_end, zp_next

        .if ZP < 2
        .error "zero page must begin at $02 or later"
        .endif
        .if zp_end - ZP > 96
        .error "zero page exceeds 96 bytes"
        .endif
        .if zp_end > 0x100
        .error "zero page ends after $FF"
        .endif

; ---- working memory ----

        .set history, WORK              ; 6 types x 128, as the model's refuted

; Between calls.
        .set between_calls, WORK+0x300  ; 24 bytes for the host calls
        .set start_position, WORK+0x318 ; 38 bytes: the position a take-back starts from

; The board lies in its page so that neither board+d,x nor slots+d,x crosses a page for a step
; d of a king or knight, whatever the square in X, nor board+d,x for the d of up to 5 king's
; steps in a line. Around it are EDGE bytes, on every square that a step off the board can
; reach. They, like the slots in the off-board half, have bit 7 set, so an unrolled ray ends
; there without a test of its own.
;
; Of the squares a piece steps to, one OR of the slots tells whether an enemy stands there:
; only a slot of White has WHITE_SLOT set and only one of Black BLACK_SLOT. EDGE, NO_SLOT and
; the pieces of the board, which slots+d,x reads for a square off the board, have neither.
        .set EDGE, 0x80
        .set NO_SLOT, 0x80              ; slot of an empty square
        .set WHITE_SLOT, 0x20
        .set BLACK_SLOT, 0x40
        .set edge_below, WORK+0x33E     ; 33 bytes
        .set board, WORK+0x35F          ; 128 bytes
        .set slots, board+8             ; of square sq at sq: 0xA0 + slot for White,
                                        ;   0xC2 + slot for Black
        .set edge_above, WORK+0x3DF     ; 33 bytes

; The lists: White's 16 squares, LIST_END, his 16 pieces and a 0; then the same for Black,
; whose slots so begin at BLACK_LIST. list_sq-0xA0,x takes X as slots has it. A loop over the
; slots of a side needs no count: LIST_END looks like the square of a living piece, but its
; piece is 0 in the list, and on the board, where it is the slot of a8, it has bit 7 set.
        .set LIST_END, 0x78
        .set list_sq, WORK+0xFB0
        .set list_piece, list_sq+17
        .set BLACK_LIST, 34
        .set fullmove, WORK+0xFF4
        .set work_end, WORK+0xFF6       ; 10 bytes are free

        .macro work name, size
        .set \name, work_next
        .set work_next, work_next+\size
        .endm

        .set work_next, WORK+0x400
        work storage_from, STORAGE_MOVES
        work storage_to, STORAGE_MOVES
        .set work_next, (work_next+31)/32*32
        work undo_from, 32
        work undo_to, 32
        work undo_piece, 32
        work undo_cap_sq, 32
        work undo_cap_slot, 32          ; as slots has it
        work undo_castle, 32
        work undo_ep, 32
        work undo_halfmove, 32
        work undo_reversible, 32
        work node_arrays, 928
        work zp_exchange, 96
        work past_hash, 4*132           ; 100 game + 32 search, a plane for each byte

        .if (storage_from - WORK) & 0xFF
        .error "the generators need storage_from at the start of a page"
        .endif
        .if STORAGE_MOVES <= 320
        .error "STORAGE_MOVES must be over 320"
        .endif
        .if work_next > list_sq
        .error "working memory exceeds 4096 bytes"
        .endif

; ---- what joins two squares ----

; Bits of JOINED. A piece gives check from a square if its ATTACKS has a bit in common. The
; low bit of the direction, STEP_BACK, tells a step from its opposite.
        .set ON_LINE, 0x80              ; alone: the same square
        .set ORTHO, 0x40
        .set DIAGONAL, 0x20
        .set WHITE_PAWN, 0x10           ; a white pawn there attacks here
        .set BLACK_PAWN, 0x08
        .set DIRECTION, 0x06
        .set STEP_BACK, 0x02
        .set KNIGHT_JUMP, 0x01
        .set THE_LINE, ORTHO+DIAGONAL+DIRECTION
        .set JOINED_CENTRE, JOINED+0x78 ; for the square itself
