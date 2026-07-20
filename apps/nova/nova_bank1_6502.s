; Extension-bank entry table.  Low-RAM callers page this image into Nova bank 1
; and enter at the fixed $C000/$C003 slots.

	.section	.bank1.entry,"ax",@progbits
	jmp	nova_caissa_boot
	jmp	nova_caissa_dispatch
	.byte	$CA
