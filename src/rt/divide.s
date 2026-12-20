@ EABI division helpers in ARMv2-safe code (no bx, no clz).
	.text
	.global __aeabi_uidivmod, __aeabi_uidiv, __aeabi_idivmod, __aeabi_idiv
@ r0/r1 -> r0 = quotient, r1 = remainder
__aeabi_uidiv:
__aeabi_uidivmod:
	cmp	r1, #0
	moveq	r0, #0
	moveq	pc, lr
	mov	r2, r1			@ divisor, shifted up to just above dividend
	mov	r3, #1			@ quotient bit
1:	cmp	r2, #0x80000000
	cmplo	r2, r0
	movlo	r2, r2, lsl #1
	movlo	r3, r3, lsl #1
	blo	1b
	mov	r1, r0			@ remainder
	mov	r0, #0
2:	cmp	r1, r2
	subhs	r1, r1, r2
	orrhs	r0, r0, r3
	movs	r3, r3, lsr #1
	movne	r2, r2, lsr #1
	bne	2b
	mov	pc, lr

__aeabi_idiv:
__aeabi_idivmod:
	stmfd	sp!, {r4, lr}
	eor	r4, r0, r1		@ quotient sign in bit 31
	and	r4, r4, #0x80000000
	orr	r4, r4, r0, lsr #31	@ remainder sign (= dividend) in bit 0
	cmp	r0, #0
	rsblt	r0, r0, #0
	cmp	r1, #0
	rsblt	r1, r1, #0
	bl	__aeabi_uidivmod
	tst	r4, #0x80000000
	rsbne	r0, r0, #0
	tst	r4, #1
	rsbne	r1, r1, #0
	ldmfd	sp!, {r4, pc}
