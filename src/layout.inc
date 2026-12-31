; Addresses of the 6502 core: zero page and working memory. Every source includes this.
;
; The Makefile sets BASE, WORK, TT, TT_KB, ZP, BOOK and STORAGE_MOVES, and CLASSIC: 1 for the evaluation
; without a network, eval_classic.s, 0 for the network, eval.s. link.ld places code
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
; Places in HASH_STATE, after the 16 castling states.
        .set KEY_EP, 16                 ; and the file
        .set KEY_BLACK, 24

; ---- the parameter block ----

; What host and core tell each other: see api.s. Words have their low byte first. Written by the host:
        .set PARAMETERS, BASE+0x40
        .set FLAGS, PARAMETERS+1        ; bit 0: use the book, if there is one; NO_TICK; the others mean nothing
        .set IN, PARAMETERS+2           ; address of what set_fen or set_board reads
        .set MOVE, PARAMETERS+4         ; for make: from, then to with the promotion bits
        .set JIFFIES, PARAMETERS+6      ; the limits of a search, 0 = none: time,
        .set NODES, PARAMETERS+8        ;   nodes, 4 bytes,
        .set DEPTH, PARAMETERS+12       ;   and depth; over 32 is 32
        .set CALLBACK, PARAMETERS+13    ; its address; none if the high byte is 0
        .set LOG, PARAMETERS+15         ; where make writes the moves of the game; none if the high byte is 0
        .set LOG_MAX, PARAMETERS+17     ; how many moves, of 2 bytes, have room there
; Written by the core:
        .set STATUS, PARAMETERS
        .set BEST, PARAMETERS+19        ; as MOVE; 0 if there is no legal move
        .set SCORE, PARAMETERS+21       ; signed, for the side to move
        .set NODES_DONE, PARAMETERS+23  ; 4 bytes
        .set DEPTH_DONE, PARAMETERS+27  ; written last; 0: none yet, or the three before it are being written
        .set GAME_STATE, PARAMETERS+28  ; see IN_PLAY and the others below
        .set COUNT, PARAMETERS+29       ; of the legal moves
        .set LIST, PARAMETERS+30        ; where they are, each as MOVE
; Its own, but part of what a host saves with a game, LOG_COUNT too:
        .set LOG_COUNT, PARAMETERS+32   ; moves in LOG
        .set STOPPED, PARAMETERS+34     ; not 0: the search has to end, or the next one if none runs. Cleared
                                        ;   by search on return and by a call refused with status 4, not
                                        ;   by init, set_fen or set_board, but by go, hint and reset of game.s;
                                        ;   a host may write 0 when no call runs
        .set VALID, PARAMETERS+35       ; 0: there is no position; 1: there is one, and LOG has all moves that
                                        ;   led to it; bit 7 set: there is one, but LOG has not
; An answer again, and no part of a game:
        .set TROUBLE, PARAMETERS+36     ; not 0: all moves failed low at the root, and that iteration goes on.
                                        ;   0 when no search runs

; The rest is that of game.s. Written by the host:
        .set HOOK, PARAMETERS+37        ; address of what hears the events; none if the high byte is 0. If the
                                        ;   hook makes it 0 while a command runs, nothing more is heard; an
                                        ;   interrupt must not: it may come right before the jump
; By the core:
        .set SIDE, PARAMETERS+39        ; to move: 0 White, 8 Black; for resign and flag the side that loses
        .set RESULT, PARAMETERS+40      ; 0 while the game goes on, then WHITE_WON, BLACK_WON or DRAWN
        .set WHY, PARAMETERS+41         ; the search ended: see DEPTH_REACHED and the others below
; The move of an event, squares and pieces as set_board has them:
        .set PIECE, PARAMETERS+42       ; that moves
        .set TAKEN, PARAMETERS+43       ; captured, or 0
        .set TAKEN_AT, PARAMETERS+44    ;   and its square, or NONE
        .set ROOK_FROM, PARAMETERS+45   ; of the rook when the king castles, or NONE
        .set ROOK_TO, PARAMETERS+46
; These 9 bytes tell another machine of a move. The host writes the first three for play, and FROM alone for targets.
        .set FROM, PARAMETERS+47
        .set TO, PARAMETERS+48
        .set PROMOTION, PARAMETERS+49   ; KNIGHT to QUEEN, or 0: none, or not said
        .set NUMBER, PARAMETERS+50      ; half-moves played since the position was set up, 2 bytes
        .set CHECK, PARAMETERS+52       ; the hash of the position, 4 bytes
        .set TEXT, PARAMETERS+56        ; of a move, 8 bytes, ASCII, ends with a 0
        .if TEXT+8 != PARAMETERS+64
        .error "the parameter block has 64 bytes"
        .endif

        .set DONE, 0
        .set BAD_POSITION, 1
        .set BAD_MOVE, 2
        .set NO_TAKE_BACK, 3
        .set NO_POSITION, 4
        .set NO_LIMIT, 5
; Those of game.s alone:
        .set GAME_IS_OVER, 6
        .set WHICH_PIECE, 7             ; PROMOTION is missing, and the move is legal with one
        .set BUSY, 8                    ; a command runs: only in A
        .set NOT_THINKING, 9            ; there is no search to end: only in A
        .set NO_ANSWER, 10              ; ponder: nothing has been played; reply: another move was expected

; GAME_STATE.
        .set IN_PLAY, 0
        .set CHECKED, 1
        .set CHECKMATE, 2
        .set STALEMATE, 3
        .set REPEATED, 4                ; for the third time or more
        .set FIFTY_MOVES, 5
        .set INSUFFICIENT, 6            ; material: nobody can mate
; What the host says of the end, so only game.s has these:
        .set RESIGNED, 7
        .set AGREED, 8                  ; a draw
        .set FLAG_FELL, 9               ; the time is lost

; In FLAGS, for game.s alone: TICK and INFO do not come, and a search has the host's CALLBACK as if there were no HOOK.
        .set NO_TICK, 2

; RESULT.
        .set WHITE_WON, 1
        .set BLACK_WON, 2
        .set DRAWN, 3

; WHY.
        .set DEPTH_REACHED, 1
        .set NODES_SEARCHED, 2
        .set TIME_UP, 3                 ; JIFFIES, or the answer to TICK
        .set MOVE_NOW, 4
        .set FROM_BOOK, 5
        .set CANCELLED, 6

; The events, in A when HOOK is called: see game.s. A later version may have more; a hook does nothing for one that it
; does not know.
        .set TICK, 0
        .set THINKING, 2
        .set INFO, 4
        .set BESTMOVE, 6
        .set HINT, 8
        .set MOVED, 10
        .set UNMOVED, 12
        .set POSITION_SET, 14
        .set TURN, 16
        .set GAMEOVER, 18
        .set REFUSED, 20

; ---- zero page ----

        .macro zp name, size
        .set \name, zp_next
        .set zp_next, zp_next+\size
        .endm

        .set zp_next, ZP
        .if CLASSIC
; The state of the evaluation, but for the sums: see eval_classic.s.
        zp turn, 1              ; what turns a square of the board into one of SQUARE, for White's pieces
        zp pawn_key, 4          ; of the pawns alone
        zp officers, 1          ; knights, bishops, rooks and queens, White's in the low half
        zp change_from, 1       ; of update_quiet: the square whose weight goes
        zp turn_left, 1         ; of set_turn
        zp turn_black, 1        ; the same as turn for Black's
        .if turn_black != turn+BLACK
        .error "turn is not by side"
        .endif
        .else
        zp acc_high, 16         ; high bytes of the accumulators of the position on the board:
                                ;   8 units as White sees it, 8 as Black. See eval.s
        zp other_half, 1        ; to be exchanged with ROW_LOW: 8, plus 0x70 if just one side sees the files
                                ;   exchanged. See eval.s
        zp log_top, 1           ; next entry of acc_log; bit 7 set: see eval.s
        .endif
        zp side, 1              ; to move: 0 White, 8 Black
        zp castle, 1
        zp ep, 1                ; NONE unless an en passant capture is legal now: move_legal
                                ;   relies on that, so set it only after testing one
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
        zp end, 2               ; where the next move goes: its address in storage_from
        zp losing, 2            ; the node's first move not yet tried: its address in storage_from
        zp table_ptr, 2         ; the entry that table_find found: see table.s
; Scores are kept as the score + 0x8000, so that an unsigned compare is right, and a negative is
; still 0 less the number. Every score of the search has a high byte from 0x0A to 0xF5.
        zp value, 2             ; of the node just ended, or what the table has
; The node that is opened: its window and depth; its first move goes to end, its checker is checker.
        zp alpha, 2
        zp beta, 2
        zp depth, 1
; The search: see search.s.
        zp window, 4            ; of the root: alpha, beta
        zp best_from, 1         ; the move to play; both 0 while none is known
        zp best_to, 1
        zp best_score, 2
        zp nodes, 4
        zp reached, 1           ; iterations completed
        zp started, 2           ; the time when the search began
        zp scratch, 16          ; attacks, generation, exchanges; no value but victim outlives a
                                ;   routine
; What make knows of the position it reached: 0 if it is not in the table and its accumulators are
; written; WAITS_QUIET or WAITS_CAPTURE if it may be in the table, and they still have to be written, by
; update_late, before anything needs them; more than those if nothing is known and they are written.
        zp seen, 1
        .set WAITS_QUIET, 1
        .set WAITS_CAPTURE, 2
        .if CLASSIC
; Here, so that no variable lies higher than with the network, and ZP may be what it may be there.
        zp pawns, 20            ; by side and file, the ranks of its pawns as bits, 0 for its second;
                                ;   an empty file at either edge
        zp free_byte, 1         ; as many bytes as with the network: tools/place.py counts on that
        .else
; The rows of the network for the last move, for as long as its accumulators may wait: of the square
; reached, the one left and a captured piece; for units 0 to 7, and (_2) for units 8 to 15.
        zp to_row, 2
        zp from_row, 2
        zp cap_row, 2
        zp to_row_2, 2
        zp from_row_2, 2
        zp cap_row_2, 2
        .endif
; end of zero page

; What take_best_capture leaves for wins_too_little: see exchange.s.
        .set victim, scratch

; Scratch of make, by position.s and eval.s: the hash key of the move.
        .set key, scratch+8
        .set kept, scratch+13
        .set pointer, scratch+14

        .set zp_end, zp_next

        .if ZP < 2
        .error "zero page must begin at $02 or later"
        .endif
        .if zp_end - ZP > 96
        .error "zero page exceeds 96 bytes"
        .endif
        .if value+1 >= 0xD0 && value+1 < 0x100
        .error "a BIT in search.s, that skips a store to value+1, would read from $D000 on"
        .endif
        .if zp_end > 0x100
        .error "zero page ends after $FF"
        .endif

; ---- working memory ----

        .set history, WORK              ; 6 types x 128, as the model's refuted

; Between calls; 47 bytes are free after these and what ponder keeps, 15 with CLASSIC.
        .set fullmove, WORK+0x300       ; 2 bytes
; Lasts from one search to the next: 0x20 or 0, in turn, what the entries of the search before
; have in bit 5 of their bound. It is the model's search_bit with that bit changed, so a new
; game begins with 0x20.
        .set other_search, WORK+0x302
; What ponder has to know to take its guess back: see game.s. Worth nothing between calls.
        .set guess, WORK+0x303          ; as FROM, TO and PROMOTION
        .set before_slot, WORK+0x306    ; undo_cap_slot of the guess, and what was before it:
        .set before_castle, WORK+0x307
        .set before_ep, WORK+0x308
        .set before_halfmoves, WORK+0x309
        .set before_reversibles, WORK+0x30A
        .set before_fullmove, WORK+0x30B
        .set before_state, WORK+0x30D   ; GAME_STATE and COUNT

        .if CLASSIC
; The pawn cache of eval_classic.s: 9 planes, one here, the others in a page of their own.
        .set CACHE_ENTRIES, 32
        .set cache_black, WORK+0x30F    ; Black's runners
        .endif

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
        .set work_page_end, WORK+0x400

; The lists: White's 16 squares, LIST_END, his 16 pieces and a 0; then the same for Black,
; whose slots so begin at BLACK_LIST. list_sq-0xA0,x takes X as slots has it. A loop over the
; slots of a side needs no count: LIST_END looks like the square of a living piece, but its
; piece is 0 in the list, and on the board, where it is the slot of a8, it has bit 7 set.
        .set LIST_END, 0x78
        .set list_sq, WORK+0xFBC
        .set list_piece, list_sq+17
        .set BLACK_LIST, 34
        .set work_end, WORK+0x1000      ; the last byte is that of Black's list

        .macro work name, size
        .set \name, work_next
        .set work_next, work_next+\size
        .endm

        .set work_next, WORK+0x400
        work storage_from, STORAGE_MOVES
        work storage_to, STORAGE_MOVES
        .if CLASSIC
; By ply, 33 bytes: see evaluate_near in eval_classic.s. Only for a search: api.s writes the list of legal moves over it.
        .set rest, WORK+0x75F
        .if work_next > rest
        .error "working memory exceeds 4096 bytes: STORAGE_MOVES is over 431"
        .endif
        .endif
        .if work_next > WORK+0x780      ; moves_end
        .error "working memory exceeds 4096 bytes: STORAGE_MOVES is over 448"
        .endif

; By ply. undo_from and undo_to are the bytes of the move, both 0 for a pass. What an undo
; array has from ply on is old data; the arrays with 33 bytes hold the state itself, that of
; the position on the board at ply.
        .set moves_end, WORK+0x780      ; of the moves, or of what is free after them
        .set work_next, moves_end
        work undo_from, 32
        work undo_to, 32
        work undo_cap_slot, 32          ; what tells unmake the kind of move: see position.s
        .set KING_QUIET, 0x81
        .set PROMOTED, 0x00
        .set CASTLED, 0x01
        work undo_castle, 32

        .if CLASSIC
        .set cache, WORK+0x800
        .set work_next, WORK+0x900
        .set PLIES, 33                  ; all have sums, by ply
        work mg_low, PLIES
        work mg_high, PLIES
        work eg_low, PLIES
        work eg_high, PLIES
        work undo_ep, 32
        work halfmoves, 33
        work reversibles, 33            ; newest earlier positions that could still repeat
        .else
; Low bytes of the accumulators, for each unit a row over the plies: a page for the side to
; move at that ply, a page for the other. Two more rows stand in for units out of range.
        .set PLIES, 16
        .set DEEP_PLY, PLIES-1          ; the first without accumulators; the last column is
                                        ;   for evaluating there: see eval.s
        .set acc_own, WORK+0x800
        .set acc_other, WORK+0x900
        .set OUT_ABOVE, 8*PLIES         ; low byte of the row for a high byte over 0
        .set OUT_BELOW, 9*PLIES         ;   and below 0
        .set acc_free, 10*PLIES

        .set work_next, acc_own+acc_free
        work undo_ep, 32
        .set LOG_SIZE, 64
        work acc_log, LOG_SIZE
; log_top is 0x80 or more when another update may not fit; one adds LOG_MOST entries at most:
; one for each unit and 11 for weights that overflow among themselves (gen_tables.c checks).
        .set LOG_MOST, 27
        .set LOG_START, 0x7F+LOG_MOST-LOG_SIZE
        .set DEEP, 0xFF                 ; log_top of a deep position: see eval.s
        .set work_next, acc_other+acc_free
        work log_base, PLIES            ; log_top before the move made at a ply
        work halfmoves, 33
        work reversibles, 33            ; newest earlier positions that could still repeat
        work deep_from, 1               ; see eval.s
        .endif
        .if work_next > WORK+0xA00
        .error "the accumulator pages are too full"
        .endif

        .set work_next, WORK+0xA00
        .set node_arrays, work_next
        work node_alpha_low, 32
        work node_alpha_high, 32
        work node_best_low, 32
        work node_best_high, 32         ; 0: no score yet
        work node_move_from, 32         ; the model's best_move
        work node_move_to, 32
        work node_depth, 32
        work node_flags, 32             ; see search.s
        work node_try, 32
        work node_beta_low, 32
        work node_beta_high, 32
        work node_hash_from, 32
        work node_hash_to, 32
        work killer_from, 64            ; the first of every ply, then the second
        work killer_to, 64
        work node_stage, 32
        work node_tried, 32
        work node_checker, 32
        work node_losing_low, 32
        work node_losing_high, 32
        work start_low, 32              ; where the node's list starts and that of the ply before ends
        work start_high, 32
        work zp_exchange, 96
; Hashes of earlier positions and, at GAME_PLIES+ply, of the one on the board: a plane for
; each byte. Those of the game end at GAME_PLIES-1, whatever their number.
        .set GAME_PLIES, 100
        .set PAST, GAME_PLIES+33
        work past_hash, 4*PAST
        .set now_hash, past_hash+GAME_PLIES
; The position the game began with, as set_board reads one: take_back goes on from here.
        .set BOARD_SIZE, 70
        work start_position, BOARD_SIZE

        .if (storage_from - WORK) & 0xFF
        .error "the generators need storage_from at the start of a page"
        .endif
        .if STORAGE_MOVES <= 320
        .error "STORAGE_MOVES must be over 320"
        .endif
        .if work_next > list_sq
        .error "working memory exceeds 4096 bytes"
        .endif

; ---- transposition table ----

; The two places of every position, or with 12 KB the first of its three: see table.s.
        .set table_first, TT
        .if TT_KB == 12
        .set table_second, TT+0x100
        .set table_bounds, TT+0x600
        .elseif TT_KB == 4
        .set table_second, TT+0x800
        .else
        .set table_second, TT+0x80
        .endif

; A place by the hash of the position after a move, which is that of ply X and one more. Out: Y.
; Changes A, C; with 12 KB, C is the lowest bit of the hash, as look_alike has it.
        .macro next_place
        .if TT_KB >= 4
        lda now_hash+PAST+1,x
        lsr
        lda now_hash+1,x
        ror
        .else
        lda now_hash+1,x
        lsr
        .endif
        tay
        .endm

; Branches if a place of the position may have it, on through this if not. In: A = bits 16 to 23 of its hash, Y; with 12 KB
; also C as next_place leaves it. Changes C.
        .macro look_alike yes
        .if TT_KB == 12
        bcs 5f
        .irp page, 0,0x100,0x200
        cmp table_first+\page,y
        beq \yes
        .endr
        bne 6f                          ; always
5:
        .irp page, 0x300,0x400,0x500
        cmp table_first+\page,y
        beq \yes
        .endr
6:
        .else
        cmp table_first,y
        beq \yes
        cmp table_second,y
        beq \yes
        .endif
        .endm

; The end of make and of a pass. Changes A; the carry is clear.
        .macro next_ply
        inc ply
        lda side
        eor #BLACK
        sta side
        clc
        rts
        .endm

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
