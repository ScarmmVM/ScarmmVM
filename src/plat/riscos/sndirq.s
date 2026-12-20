@ SoundDMA Level 1 handler for ScarmmVM (RISC OS 3.10, VIDC1).
@ SoundDMA calls [block+0] in IRQ mode (IRQs disabled) with
@   r6 -ve if Level0 changed, r8 = sample period (us), r9 = this block,
@   r10 = buffer end, r11 = buffer increment (= channels), r12 = buffer start;
@ return address in lr. (RISC OS Sources/HWSupport/Sound/Sound0 + Sound1 Level1Fill.)
@ The C renderer runs in SVC mode (bigger stack) with IRQs still disabled.
	.text
	.global snd_level1_block, snd_level1_fill
	.extern vidc_fill

snd_level1_block:
	.word	snd_level1_fill		@ fill code
	.word	snd_level1_fixup	@ overrun fixup (never called on RISC OS)
	.word	0			@ log table   (copied from the previous handler at install)
	.word	0			@ amp table   (copied from the previous handler at install)
	.space	64

snd_level1_fill:
	stmfd	sp!, {r0-r12, lr}	@ on the IRQ stack
	mov	r0, r12			@ buffer start
	mov	r1, r10			@ buffer end
	mov	r2, r11			@ channels / increment
	mov	r3, r8			@ sample period
	mov	r9, pc			@ current PSR bits (IRQ mode, I set)
	orr	r8, r9, #3		@ same flags, SVC mode
	teqp	r8, #0
	mov	r0, r0			@ no banked register access straight after a mode change
	stmfd	sp!, {lr}		@ preserve r14_svc
	bl	vidc_fill
	ldmfd	sp!, {lr}
	teqp	r9, #0			@ back to IRQ mode
	mov	r0, r0
	ldmfd	sp!, {r0-r12, pc}

snd_level1_fixup:
	mov	pc, lr
