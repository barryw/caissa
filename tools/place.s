; Puts Caissa where a host wants it, in the machine: a routine of the host's side, no part of the engine. Position-
; independent, so build/6502/place.bin may lie anywhere, and is of no use any more when it has returned.
; tools/place.py does the same on another computer. docs/EMBEDDING.md, "Placing the engine when it is loaded", says how.
;
; The host loads build/6502/caissa.rel, the image and its table (see tools/relocatable.py), to any place, fills in 16
; bytes of zero page of its choice, the block, from $02 to $FF, and does a JSR to the first byte with X = the address of the block:
;
;       +0      where the file lies, 2 bytes, low one first, like the others
;       +2      BASE, where the engine is to lie. It may be where the file lies, and the two may overlap
;       +4      WORK, its working memory, 4,096 bytes
;       +6      TT, its table; without one (TT_KB=0) only that it begins a page counts
;       +8      ZP, 1 byte, the first of the engine's bytes in the zero page
;       +9      the routine's own, 7 bytes
;
; It returns A = 0, and the image lies at BASE; or what is wrong, and then nothing has changed but the block:
        .set NOT_A_PAGE, 1              ; BASE, WORK or TT does not begin a page
        .set BAD_ZERO_PAGE, 2           ; ZP is below $02, or fewer than 89 bytes are left from there
        .set NOT_RAM, 3                 ; something would touch page 0 or 1, $D000-$DFFF or $FF00-$FFFF
        .set OVERLAP, 4                 ; of image, WORK and TT with each other
; It does not look whether the file is right and whole: the host does, before.
; It cannot know which ROMs the host switches out while the engine runs, so it does not ask. What it reads, the file,
; must be RAM that the processor sees; what it only writes, the image at another place, may be under a ROM.
;
; - Changes A, X, Y, the flags, the block, the file and the image's new place, and nothing else. I is not touched; D is
;   clear afterwards. It takes 6 bytes of stack, its return address included.
; - The block is used up: write all of it again before another call. So is the file: load it again to place it again.
; - Interrupts may go on. They must leave the block, the file and the image's new place alone, may not call the engine's
;   stop before this has returned, and need a stack like any other time.
; - Neither the new place nor the file may cover this routine, nor what the host's interrupt needs.

        .set FROM, 0
        .set BASE, 2                    ; low byte, once it is known to be 0: how many pages the image has;
        .set WORK, 4                    ;   and so the others
        .set TT, 6
        .set ZP, 8
        .set AT, 9                      ; a byte of the file
        .set TABLE, 11                  ; and of the table in it
        .set ADD, 13                    ; to each byte of a list; then the pages to move
        .set LENGTH, 14                 ; of the image

        .set ZP_SIZE, 89                ; zp_end-ZP of layout.inc: tests/test_place.py compares them
        .set HEADER_TT_PAGES, 0x2B      ; from BASE; the length, 2 bytes, is 2 behind it

; The next byte, for a pointer in the block. Changes N, Z.
        .macro next pointer
        inc \pointer,x
        bne .Lsame\@
        inc \pointer+1,x
.Lsame\@:
        .endm

; The byte before. Changes A, N, Z.
        .macro before pointer
        lda \pointer,x
        bne .Lsame\@
        dec \pointer+1,x
.Lsame\@:
        dec \pointer,x
        .endm

; Does one of two regions begin in the other?
        .macro apart one, other
        lda \one+1,x
        sec
        sbc \other+1,x
        cmp \other,x
        bcc overlap
        lda \other+1,x
        sec
        sbc \one+1,x
        cmp \one,x
        bcc overlap
        .endm

        .text
        .globl place
place:  cld
        lda BASE,x
        ora WORK,x
        ora TT,x
        beq 1f
        lda #NOT_A_PAGE
        rts
1:      lda ZP,x
        cmp #2
        bcc 2f
        cmp #0x101-ZP_SIZE
        bcc 3f
2:      lda #BAD_ZERO_PAGE
        rts

; How long are they?
3:      lda #16
        sta WORK,x
        lda FROM,x
        clc
        adc #HEADER_TT_PAGES
        sta AT,x
        lda FROM+1,x
        adc #0
        sta AT+1,x
        lda (AT,x)
        sta TT,x
        next AT
        next AT
        lda (AT,x)
        sta LENGTH,x
        next AT
        lda (AT,x)
        sta LENGTH+1,x
        lda LENGTH,x
        cmp #1                          ; carry: a page that is not full
        lda LENGTH+1,x
        adc #0
        sta BASE,x

; Is each in RAM?
        ldy #3
1:      lda BASE,x                      ; then WORK and TT
        beq 3f                          ; no table
        clc
        adc BASE+1,x
        bcs 2f                          ; it has $FF00 or goes on behind it
        cmp #0xD1                       ; the first page after it
        lda BASE+1,x
        bcs 4f
        cmp #2
        bcs 3f
2:      lda #NOT_RAM
        rts
4:      cmp #0xE0
        bcc 2b
3:      inx
        inx
        dey
        bne 1b
        txa
        sec
        sbc #6
        tax

        apart WORK, BASE
        lda TT,x
        beq patch
        apart TT, BASE
        apart TT, WORK
        bcs patch                       ; always
overlap:
        lda #OVERLAP
        rts

; The four lists, for BASE, WORK, TT and ZP.
patch:  lda ZP,x
        pha
        lda TT+1,x
        pha
        lda WORK+1,x
        pha
        lda BASE+1,x
        pha
        lda LENGTH,x
        clc
        adc FROM,x
        sta TABLE,x
        lda LENGTH+1,x
        adc FROM+1,x
        sta TABLE+1,x
        ldy #4
1:      lda FROM,x
        sta AT,x
        lda FROM+1,x
        sta AT+1,x
        pla
        sec
        sbc (TABLE,x)                   ; what the image is linked for
        sta ADD,x
2:      next TABLE
        lda (TABLE,x)
        beq 5f
        cmp #0xFF
        bcc 3f
        sbc #1                          ; 254, and only a step on the way
        clc
3:      adc AT,x
        sta AT,x
        bcc 4f
        inc AT+1,x
4:      lda (TABLE,x)
        cmp #0xFF
        beq 2b
        lda (AT,x)
        clc
        adc ADD,x
        sta (AT,x)
        clv
        bvc 2b                          ; always
5:      next TABLE
        dey
        bne 1b

; To its place, from the end that the other does not cover.
        lda BASE,x
        sta ADD,x
        lda #0
        sta BASE,x
        ldy LENGTH,x
        lda FROM+1,x
        cmp BASE+1,x
        bcc down
        bne up
        lda FROM,x
        beq done                        ; it is there
up:     lda (FROM,x)
        sta (BASE,x)
        next FROM
        next BASE
        dey
        bne up
        dec ADD,x
        bne up
        lda #0
done:   rts

down:   lda FROM,x
        clc
        adc LENGTH,x
        sta FROM,x
        lda FROM+1,x
        adc LENGTH+1,x
        sta FROM+1,x
        lda LENGTH,x
        sta BASE,x
        lda BASE+1,x
        clc
        adc LENGTH+1,x
        sta BASE+1,x
1:      before FROM
        before BASE
        lda (FROM,x)
        sta (BASE,x)
        dey
        bne 1b
        dec ADD,x
        bne 1b
        lda #0
        rts
