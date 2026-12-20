@ RISC OS Absolute entry: loaded and entered at &8000 in user mode (26-bit).
	.section .text.start, "ax"
	.global _start
_start:
	swi	0x10			@ OS_GetEnv -> r1 = RAM limit
	mov	sp, r1			@ stack grows down from top of app slot
	ldr	r0, =__bss_start
	ldr	r1, =__bss_end
	mov	r2, #0
1:	cmp	r0, r1
	strlo	r2, [r0], #4
	blo	1b
	bl	main
	ldr	r1, =0x58454241		@ "ABEX"
	mov	r2, r0
	mov	r0, #0
	swi	0x11			@ OS_Exit
