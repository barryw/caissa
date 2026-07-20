; Fixed low-RAM ABI used by NovaChess.  Each public entry is exactly one JMP, so
; the table remains compatible with the retired ca65 engine ($4000 + n*3).
; The implementation runs from low RAM while bank 1 is swapped between Nova's
; primary ROM and the Caissa extension image at $C000.

	.section	.nova_abi,"ax",@progbits
	.globl	nova_chess_engine_start
	.globl	nova_chess_init_piece_lists
	.globl	nova_chess_generate_legal_moves
	.globl	nova_chess_find_best_move
	.globl	nova_chess_make_move
	.globl	nova_chess_begin_game
	.globl	nova_chess_commit_move
	.globl	nova_chess_unmake_move
	.globl	nova_chess_is_square_attacked
	.globl	nova_chess_check_king_in_check
	.globl	nova_chess_record_position
	.globl	nova_chess_clear_position_history
	.globl	nova_chess_check_repetition
	.globl	nova_chess_check_game_state
	.globl	nova_chess_tt_clear
	.globl	nova_chess_reserve_tt
	.globl	nova_chess_load_bank
	.globl	nova_tt_clear_fast
	.globl	__stack

	.zeropage	__rc0
	.zeropage	__rc1

nova_chess_engine_start:                 jmp .Lboot
nova_chess_init_piece_lists:             jmp .Lcmd_init
nova_chess_generate_legal_moves:         jmp .Lcmd_generate
nova_chess_find_best_move:               jmp .Lcmd_best
nova_chess_make_move:                    jmp .Lmove_make
nova_chess_begin_game:                   jmp .Lcmd_begin
nova_chess_commit_move:                  jmp .Lmove_commit
nova_chess_unmake_move:                  jmp .Lcmd_undo
nova_chess_is_square_attacked:           jmp .Lcmd_attacked
nova_chess_check_king_in_check:          jmp .Lcmd_in_check
nova_chess_record_position:              jmp .Lcmd_record
nova_chess_clear_position_history:       jmp .Lcmd_clear_history
nova_chess_check_repetition:             jmp .Lcmd_repetition
nova_chess_check_game_state:             jmp .Lcmd_state
nova_chess_tt_clear:                     jmp .Lcmd_tt_clear
nova_chess_reserve_tt:                   jmp .Lreserve_tt
nova_chess_load_bank:                    jmp .Lload_bank

REG_ROMSWAP       = $A03F
ROMSWAP_PRIMARY   = $02
ROMSWAP_EXTENSION = $04
NOVA_BANK_BOOT    = $C000
NOVA_BANK_DISPATCH = $C003

.Lboot:
	; -nostartfiles omits llvm-mos's __do_init_stack. RS0 (__rc0/1) is the
	; software stack pointer used by recursive search, so initialize it before
	; entering any C code (the standard runtime writes exactly __stack here).
	lda	#mos16lo(__stack)
	sta	__rc0
	lda	#mos16hi(__stack)
	sta	__rc1
	php
	sei
	lda	#ROMSWAP_EXTENSION
	sta	REG_ROMSWAP
	jsr	NOVA_BANK_BOOT
	lda	#ROMSWAP_PRIMARY
	sta	REG_ROMSWAP
	jsr	.Lreserve_tt
	plp
	lda	nova_result
	ldx	#0
	rts

; Move/commit use the legacy register ABI: A=from, X=to.  Capture both before
; loading the mailbox command byte.
.Lmove_make:
	sta	nova_move_from
	stx	nova_move_to
	lda	#4
	bne	.Ldispatch
.Lmove_commit:
	sta	nova_move_from
	stx	nova_move_to
	lda	#6
	bne	.Ldispatch

.Lcmd_init:          lda #1
	bne .Ldispatch
.Lcmd_generate:      lda #2
	bne .Ldispatch
.Lcmd_best:          lda #3
	bne .Ldispatch
.Lcmd_begin:         lda #5
	bne .Ldispatch
.Lcmd_undo:          lda #7
	bne .Ldispatch
.Lcmd_attacked:      lda #8
	bne .Ldispatch
.Lcmd_in_check:      lda #9
	bne .Ldispatch
.Lcmd_record:        lda #10
	bne .Ldispatch
.Lcmd_clear_history: lda #11
	bne .Ldispatch
.Lcmd_repetition:    lda #12
	bne .Ldispatch
.Lcmd_state:         lda #13
	bne .Ldispatch
.Lcmd_tt_clear:      lda #14

.Ldispatch:
	sta	nova_command
	php
	sei
	lda	#ROMSWAP_EXTENSION
	sta	REG_ROMSWAP
	jsr	NOVA_BANK_DISPATCH
	lda	#ROMSWAP_PRIMARY
	sta	REG_ROMSWAP
	plp
	lda	nova_result
	ldx	#0
	rts

; Reserve the Nova TT from the allocator-managed low XRAM heap.  NovaChess is a
; standalone runtime and does not link the large XMC command processor, so this
; small raw-allocation path follows the same canonical bitmap contract directly:
; find 160 free pages (TT12 * 10 bytes = 40 KiB), mark them used, and update the
; shared usage count. Raw reservations intentionally have no named-directory
; entry and live until the runtime exits. Returns A=0 and publishes nova_tt_base,
; or A=1 with nova_tt_ready=0 when no contiguous run is available.
;
; XMC metadata: control/bitmap page $07FA00, bitmap $10-$8F, magic $0F=$A5.
; Window 3 maps at $BF00 and uses $BA21-$BA23; $BA16 bit 3 enables it.
	.zeropage	__rc2
	.zeropage	__rc3
	.zeropage	__rc4
	.zeropage	__rc5

XMC_WINCTL = $BA16
XMC_W3AL   = $BA21
XMC_W3AM   = $BA22
XMC_W3AH   = $BA23
WIN3       = $BF00
TT_BITMAP_BYTES = 20
TT_PAGES        = 160

.Lreserve_tt:
	lda	XMC_WINCTL
	ora	#$08
	sta	XMC_WINCTL
	lda	#0
	sta	XMC_W3AL
	lda	#$FA
	sta	XMC_W3AM
	lda	#$07
	sta	XMC_W3AH
	lda	WIN3+$0F
	cmp	#$A5
	beq	.Ltt_scan

	; First allocator use: clear the five canonical metadata pages ($07FA-$07FE).
	ldx	#$FA
.Ltt_init_page:
	stx	XMC_W3AM
	ldy	#0
	lda	#0
.Ltt_init_byte:
	sta	WIN3,y
	iny
	bne	.Ltt_init_byte
	inx
	cpx	#$FF
	bne	.Ltt_init_page
	lda	#$FA
	sta	XMC_W3AM
	lda	#1
	sta	WIN3+$03
	lda	#$A5
	sta	WIN3+$0F

.Ltt_scan:
	; A previous engine reload in this same runtime leaves a tiny private tag in
	; the allocator control page. Its bitmap reservation remains authoritative.
	lda	WIN3+$00
	cmp	#$CA
	bne	.Ltt_scan_fresh
	lda	#0
	sta	nova_tt_base
	lda	WIN3+$01
	sta	nova_tt_base+1
	lda	WIN3+$02
	sta	nova_tt_base+2
	lda	#1
	sta	nova_tt_ready
	lda	#0
	rts
.Ltt_scan_fresh:
	ldx	#0
	lda	#0
	sta	__rc2                 ; consecutive free bitmap-byte count
.Ltt_scan_byte:
	lda	WIN3+$10,x
	bne	.Ltt_used
	inc	__rc2
	lda	__rc2
	cmp	#TT_BITMAP_BYTES
	beq	.Ltt_found
	inx
	bpl	.Ltt_scan_byte
	jmp	.Ltt_fail
.Ltt_used:
	lda	#0
	sta	__rc2
	inx
	bpl	.Ltt_scan_byte

.Ltt_found:
	; X is the last free bitmap byte. Convert first byte to a 16-bit page index.
	txa
	sec
	sbc	#TT_BITMAP_BYTES-1
	tax
	stx	__rc3
	lda	#$FF
	ldy	#TT_BITMAP_BYTES
.Ltt_mark:
	sta	WIN3+$10,x
	inx
	dey
	bne	.Ltt_mark

	lda	__rc3
	sta	__rc4
	lda	#0
	sta	__rc5
	asl	__rc4
	rol	__rc5
	asl	__rc4
	rol	__rc5
	asl	__rc4
	rol	__rc5

	; used_pages += 160, preserving other applications' allocator state.
	lda	WIN3+$05
	clc
	adc	#<TT_PAGES
	sta	WIN3+$05
	lda	WIN3+$06
	adc	#>TT_PAGES
	sta	WIN3+$06

	lda	#0
	sta	nova_tt_base
	lda	__rc4
	sta	nova_tt_base+1
	lda	__rc5
	sta	nova_tt_base+2
	lda	#$CA
	sta	WIN3+$00
	lda	__rc4
	sta	WIN3+$01
	lda	__rc5
	sta	WIN3+$02
	lda	#1
	sta	nova_tt_ready
	lda	#0
	rts

.Ltt_fail:
	lda	#0
	sta	nova_tt_ready
	lda	#1
	rts

; After NovaChess FIO-loads the 27,024-byte low PRG payload, this routine changes the last
; filename byte (CHESSENG/CHESSRUL -> CHESSENX/CHESSRUX), loads the raw bank file
; directly into XRAM shelf slot 0, and pages it into bank 1. Keeping this setup
; in the engine image saves scarce primary runtime ROM.
FIO_CMD       = $B9A0
FIO_STATUS    = $B9A1
FIO_ERRCODE   = $B9A2
FIO_SRCL      = $B9A4
FIO_SRCH      = $B9A5
FIO_ENDL      = $B9A6
FIO_ENDH      = $B9A7
FIO_GSPACE    = $B9AA
FIO_GADDRL    = $B9AB
FIO_GADDRH    = $B9AC
FIO_GLENL     = $B9AD
FIO_GLENH     = $B9AE
FIO_DIRTYPE   = $B9AF
FIO_NAME      = $B9B0
FIO_CMD_XPAGE = $29
FIO_OK        = $02
FIO_PAGE_XRAM = $00
; Arty's page-in stream is intentionally a no-op. Its NovaHost writes target
; $04 directly into bank 1 through the PS ROM-load port. Other hosts reject
; this target, so the loader falls back to the portable XRAM + PGD path below.
FIO_PAGE_EXTROM = $04
PGD_CMD       = $BA76
PGD_SRCL      = $BA78
PGD_SRCM      = $BA79
PGD_SRCH      = $BA7A
PGD_WORDSL    = $BA7B
PGD_WORDSH    = $BA7C

.Lload_bank:
	bne	.Lbank_fail             ; propagate a failed low-PRG fio_load
	lda	#'X'
	sta	FIO_NAME+7
	lda	#0                      ; raw bank file offset $000000
	sta	FIO_SRCL
	sta	FIO_SRCH
	lda	#0
	sta	FIO_ENDL
	sta	FIO_ENDH
	sta	FIO_GADDRL              ; XRAM destination $060000
	sta	FIO_GADDRH
	lda	#$06
	sta	FIO_GSPACE
	lda	#0                      ; length $4000, destination offset $0000
	sta	FIO_GLENL
	sta	FIO_STATUS
	sta	FIO_ERRCODE
	lda	#$40
	sta	FIO_GLENH

	; Arty-native path: its host streams the file straight into ext_rom.
	lda	#FIO_PAGE_EXTROM
	sta	FIO_DIRTYPE
	lda	#FIO_CMD_XPAGE
	sta	FIO_CMD
.Ldirect_wait:
	lda	FIO_STATUS
	beq	.Ldirect_wait
	cmp	#FIO_OK
	beq	.Lbank_validate

	; Portable path: stage in XRAM, then ask the hardware page-in controller to
	; copy the 16 KiB slot into bank 1. This remains the ULX3S/emulator path.
	lda	#FIO_PAGE_XRAM
	sta	FIO_DIRTYPE
	lda	#0
	sta	FIO_STATUS
	sta	FIO_ERRCODE
	lda	#FIO_CMD_XPAGE
	sta	FIO_CMD
.Lxram_wait:
	lda	FIO_STATUS
	beq	.Lxram_wait
	cmp	#FIO_OK
	bne	.Lbank_fail

	lda	#0                      ; page $060000, $2000 words
	sta	PGD_SRCL
	sta	PGD_SRCM
	sta	PGD_WORDSL
	lda	#$06
	sta	PGD_SRCH
	lda	#$20
	sta	PGD_WORDSH
	lda	#1
	sta	PGD_CMD

.Lbank_validate:
	; Never enter an unrelated/stale extension. This also turns an unsupported
	; bank-load mechanism into NovaChess's existing engine-load dialog instead
	; of an empty board and a runaway search.
	php
	sei
	lda	#ROMSWAP_EXTENSION
	sta	REG_ROMSWAP
	lda	NOVA_BANK_DISPATCH+3
	cmp	#$CA
	bne	.Lbank_bad
	lda	#ROMSWAP_PRIMARY
	sta	REG_ROMSWAP
	plp
	lda	#0
	rts
.Lbank_bad:
	lda	#ROMSWAP_PRIMARY
	sta	REG_ROMSWAP
	plp
.Lbank_fail:
	lda	#1
	rts

; Clear the 40 KiB TT with Nova's unified DMA fill. A CPU/window loop is very
; slow because every XRAM-window store is synchronized; DMA is the intended
; hardware bulk-transfer interface. Disable the TT on a DMA error so search
; remains correct with ordinary keyless misses.
DMA_CMD_REG       = $BA63
DMA_STATUS_REG    = $BA64
DMA_SRCSPACE      = $BA66
DMA_DSTSPACE      = $BA67
DMA_SRCL          = $BA68
DMA_SRCM          = $BA69
DMA_SRCH          = $BA6A
DMA_DSTL          = $BA6B
DMA_DSTM          = $BA6C
DMA_DSTH          = $BA6D
DMA_LENL          = $BA6E
DMA_LENM          = $BA6F
DMA_LENH          = $BA70
DMA_MODE_REG      = $BA71
DMA_FILLVALUE     = $BA72
DMA_CMD_START     = $01
DMA_STATUS_BUSY   = $01
DMA_STATUS_OK     = $02
DMA_MODE_FILL     = $01
DMA_SPACE_XRAM    = $05

	.section	.bank1.text,"ax",@progbits
nova_tt_clear_fast:
	lda	nova_tt_ready
	beq	.Lclear_done
	lda	#DMA_SPACE_XRAM
	sta	DMA_DSTSPACE
	lda	nova_tt_base
	sta	DMA_DSTL
	lda	nova_tt_base+1
	sta	DMA_DSTM
	lda	nova_tt_base+2
	sta	DMA_DSTH
	lda	#0
	sta	DMA_LENL
	sta	DMA_LENH
	sta	DMA_FILLVALUE
	lda	#$A0                    ; $00A000 = 40 KiB
	sta	DMA_LENM
	lda	#DMA_MODE_FILL
	sta	DMA_MODE_REG
	sta	DMA_CMD_REG
.Lclear_wait:
	lda	DMA_STATUS_REG
	cmp	#DMA_STATUS_BUSY
	beq	.Lclear_wait
	cmp	#DMA_STATUS_OK
	beq	.Lclear_done
	dec	nova_tt_ready
.Lclear_done:
	rts
