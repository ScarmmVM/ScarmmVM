@ memcpy / memset / memmove for the ARM250 (ARMv2a): word and 32-byte LDM/STM block moves.
@ No caches on the ARM250, so moving 8 registers per instruction is what makes copies fast.
	.text
	.global memcpy, memset, memmove

@ void *memcpy(void *d, const void *s, size_t n)
memcpy:
	mov	ip, r0
	eor	r3, r0, r1
	tst	r3, #3			@ same alignment?
	bne	.Lcbytes
.Lcalign:				@ copy bytes until word aligned
	tst	r0, #3
	beq	.Lcwords
	subs	r2, r2, #1
	bmi	.Lcdone
	ldrb	r3, [r1], #1
	strb	r3, [r0], #1
	b	.Lcalign
.Lcwords:
	stmfd	sp!, {r4-r10}
.Lc32:
	subs	r2, r2, #32
	ldmgeia	r1!, {r3-r10}
	stmgeia	r0!, {r3-r10}
	bge	.Lc32
	add	r2, r2, #32
.Lc4:
	subs	r2, r2, #4
	ldrge	r3, [r1], #4
	strge	r3, [r0], #4
	bge	.Lc4
	add	r2, r2, #4
	ldmfd	sp!, {r4-r10}
.Lcbytes:
	subs	r2, r2, #1
	ldrgeb	r3, [r1], #1
	strgeb	r3, [r0], #1
	bgt	.Lcbytes
.Lcdone:
	mov	r0, ip
	mov	pc, lr

@ void *memset(void *d, int c, size_t n)
memset:
	mov	ip, r0
	and	r1, r1, #0xFF
.Lsalign:
	tst	r0, #3
	beq	.Lswords
	subs	r2, r2, #1
	bmi	.Lsdone
	strb	r1, [r0], #1
	b	.Lsalign
.Lswords:
	orr	r1, r1, r1, lsl #8
	orr	r1, r1, r1, lsl #16
	stmfd	sp!, {r4-r8}
	mov	r3, r1
	mov	r4, r1
	mov	r5, r1
	mov	r6, r1
	mov	r7, r1
	mov	r8, r1
.Ls28:
	subs	r2, r2, #28
	stmgeia	r0!, {r1, r3-r8}
	bge	.Ls28
	add	r2, r2, #28
.Ls4:
	subs	r2, r2, #4
	strge	r1, [r0], #4
	bge	.Ls4
	add	r2, r2, #4
	ldmfd	sp!, {r4-r8}
.Lsbytes:
	subs	r2, r2, #1
	strgeb	r1, [r0], #1
	bgt	.Lsbytes
.Lsdone:
	mov	r0, ip
	mov	pc, lr

@ void *memmove(void *d, const void *s, size_t n)
memmove:
	cmp	r0, r1
	bls	memcpy			@ forward copy is safe when d <= s
	add	r3, r1, r2
	cmp	r0, r3
	bhs	memcpy			@ no overlap
	mov	ip, r0
	add	r0, r0, r2
	add	r1, r1, r2
.Lmback:
	subs	r2, r2, #1
	ldrgeb	r3, [r1, #-1]!
	strgeb	r3, [r0, #-1]!
	bgt	.Lmback
	mov	r0, ip
	mov	pc, lr

@ int line_same(const void *a, const void *b): 1 if the 320 bytes at a and b (word-aligned)
@ are equal. Block loads, 16 bytes from each side per step.
	.global	line_same
line_same:
	stmfd	sp!, {r4-r9, lr}
	mov	r2, #20				@ 20 x 16 = 320 bytes
1:	ldmia	r0!, {r3-r6}
	ldmia	r1!, {r7-r9, lr}
	cmp	r3, r7
	cmpeq	r4, r8
	cmpeq	r5, r9
	cmpeq	r6, lr
	bne	2f
	subs	r2, r2, #1
	bne	1b
	mov	r0, #1
	ldmfd	sp!, {r4-r9, pc}
2:	mov	r0, #0
	ldmfd	sp!, {r4-r9, pc}
