/* port/shim/tasker_arm9.S -- ARM9 cooperative fiber context switch for Nintendo DS.
 * Context layout: 10 words = { r4, r5, r6, r7, r8, r9, r10, r11, sp, lr } = 40 bytes,
 * stored directly inside TASK.TskEnv[12] (48 bytes). */
	.syntax unified
	.arm
	.text
	.align 2

	.global arm9_ctx_swap
	.type arm9_ctx_swap, %function
arm9_ctx_swap:
	stmia	r0, {r4-r11, sp, lr}
	ldmia	r1, {r4-r11, sp, lr}
	bx	lr

	.global arm9_fiber_trampoline
	.type arm9_fiber_trampoline, %function
arm9_fiber_trampoline:
	mov	r0, r4
	blx	r5
1:	b	1b

/* void arm9_call_on_stack(void (*fn)(void *), void *arg, void *top): runs fn(arg) on another stack. */
	.global arm9_call_on_stack
	.type arm9_call_on_stack, %function
arm9_call_on_stack:
	push	{r4, lr}
	mov	r4, sp
	mov	sp, r2
	mov	r3, r0
	mov	r0, r1
	blx	r3
	mov	sp, r4
	pop	{r4, lr}
	bx	lr
