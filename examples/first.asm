// The first move of a game by the Caissa engine, for KickAssembler. docs/GETTING-STARTED.md explains it.
// first.a is the same for ACME and first.s for ca65: all three make the same file, first.prg.

.const CAISSA_BASE = $2000              // where the engine lies
        #import "caissa.asm"            // its names: caissa_go and so on

.const CHROUT = $ffd2                   // of the KERNAL: prints the character in A

        * = $0801
        .word basic_end, 2026           // 2026 SYS 2061
        .byte $9e
        .text "2061"
        .byte 0
basic_end:
        .word 0

start:  jsr caissa_new_game             // the usual position, White to move
        lda #3
        sta caissa_depth                // how far to think: 3 half-moves
        jsr caissa_go                   // the engine thinks for White, and plays
        bne wrong                       // A = 0: done
        jsr caissa_write_text           // the move as e2e4, in ASCII, with a 0 at the end
        ldx #0
next:   lda caissa_text,x
        beq done
        cmp #$40
        bcc print                       // a digit
        and #$5f                        // a small letter: the C64 begins with capitals
print:  jsr CHROUT                      // keeps X
        inx
        bne next                        // always
wrong:  ora #$30                        // the status as a digit
        jsr CHROUT
done:   rts                             // to BASIC

        * = CAISSA_BASE
        .import binary "core.bin"
