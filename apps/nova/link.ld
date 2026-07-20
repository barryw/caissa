/* Caissa image for NovaChess.
 *
 * File layout: 2-byte $3670 load address, a fixed 27,024-byte low-RAM payload,
 * then a fixed 16 KiB extension-bank image. The ABI remains at $4000 and
 * NovaChess pages the extension into bank 1 at $C000.
 */

__rc0 = 0x50;
INCLUDE imag-regs.ld
ASSERT(__rc31 == 0x006f, "Inconsistent Nova zero-page map.")

MEMORY {
    zp (rw)       : ORIGIN = __rc31 + 1, LENGTH = 0x90 - (__rc31 + 1)
    engine_bss(rw): ORIGIN = 0x2000, LENGTH = 0x1670
    engine_low2(rx): ORIGIN = 0x3670, LENGTH = 0x0990
    engine_low(rx): ORIGIN = 0x4000, LENGTH = 0x6000
    bank1 (rx)    : ORIGIN = 0xC000, LENGTH = 0x4000
}

REGION_ALIAS("c_readonly", engine_low)
REGION_ALIAS("c_writeable", engine_bss)

SECTIONS {
    .nova_low2 : {
        *(.nova_low2.text .nova_low2.text.*)
        *(.nova_low2.rodata .nova_low2.rodata.*)
    } >engine_low2

    .nova_abi : {
        KEEP(*(.nova_abi))
    } >engine_low

    .bank1.entry : {
        KEEP(*(.bank1.entry))
    } >bank1
    .bank1.text : {
        *(.bank1.text .bank1.text.*)
    } >bank1
    .bank1.rodata : {
        *(.bank1.rodata .bank1.rodata.*)
    } >bank1

    .nova_abi_data (NOLOAD) : {
        KEEP(*(.nova_abi_data.00_effort))
        KEEP(*(.nova_abi_data.01_elapsed))
        KEEP(*(.nova_abi_data.02_result))
        KEEP(*(.nova_abi_data.03_command))
        KEEP(*(.nova_abi_data.04_difficulty))
        KEEP(*(.nova_abi_data.05_player))
        KEEP(*(.nova_abi_data.06_board))
        KEEP(*(.nova_abi_data.07_best_from))
        KEEP(*(.nova_abi_data.08_best_to))
        KEEP(*(.nova_abi_data.09_move_count))
        KEEP(*(.nova_abi_data.10_moves_from))
        KEEP(*(.nova_abi_data.11_moves_to))
        KEEP(*(.nova_abi_data.12_move_from))
        KEEP(*(.nova_abi_data.13_move_to))
        KEEP(*(.nova_abi_data.14_tt_base))
        KEEP(*(.nova_abi_data.15_tt_ready))
    } >engine_bss

    INCLUDE c.ld

}

/* The C soft stack grows down through the unused portion of engine_bss. */
__stack = 0x3670;

ASSERT(__heap_start <= __stack, "Nova engine BSS/static stack collides with low code.")

OUTPUT_FORMAT {
    SHORT(ORIGIN(engine_low2))
    FULL(engine_low2)
    FULL(engine_low)
    FULL(bank1)
}
