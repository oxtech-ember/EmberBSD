/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Run the interrupt stubs of sys/arch/amd64/amd64/vector.S in user space.
 * ember/tests/amd64-intr-stack.sh extracts the stubs; this file supplies the
 * privileged instructions, the per-CPU variables and the way in and out.
 */
#include "offsets.h"

#define	_C_LABEL(x)	x
#define	IDTVEC(name)	.globl X ## name; .type X ## name,@function; X ## name:
#define	IDTVEC_END(name) .size X ## name, . - X ## name
#define	TEXT_USER_BEGIN
#define	TEXT_USER_END
#define	CPUVAR(x)	cpu_ ## x
#define	KMSAN_ENTER
#define	XEN_ONLY2(x,y)
#define	CLI2(a,b)	nop
#define	STI(a)		nop
#define	cli		nop
#define	sti		nop
#define	wrmsr		nop
#define	INTRFASTEXIT	jmp test_exit
/* The Xintr_ entry is not run: HWFRAME below stands for it. */
#define	INTRENTRY	ud2
#define	GSEL(a,b)	8
#define	GCODE_SEL	1
#define	SEL_KPL		0
#define	T_ASTFLT	TEST_ASTFLT
#define	IREENT_MAGIC	TEST_IREENT_MAGIC
#define	IPL_HIGH	7
#define	IPL_CLOCK	7
#define	IPL_NET		6
#define	LIR_IPI		63
#define	LIR_TIMER	62
#define	LIR_HV		61
#define	MSR_X2APIC_BASE	0
#define	MSR_X2APIC_EOI	0
#define	LAPIC_EOI	0

#include "frameasm.inc"
#include "vector-macros.inc"

#define	voidop(num)

	.text
#include "vector-lapic.inc"
INTRSTUB(test,0,voidop,voidop,voidop,voidop,voidop)
#include "spllower.inc"

/* Take the old level from the frame, as Xdoreti() does. */
	.globl	Xdoreti
Xdoreti:
	popq	%rbx
	movq	%rbx,test_ppl
	movq	%rsp,test_rsp
test_exit:
	movq	test_saved_rsp,%rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbp
	popq	%rbx
	ret

#define	SAVE								\
	pushq	%rbx; pushq %rbp; pushq %r12; pushq %r13;		\
	pushq	%r14; pushq %r15;					\
	movq	%rsp,test_saved_rsp

/* The CPU aligns %rsp to 16 bytes and pushes five words. */
#define	HWFRAME								\
	andq	$-16,%rsp;						\
	pushq	$16; pushq $0; pushfq; pushq $8; pushq $0;		\
	pushq	$0; pushq $T_ASTFLT;					\
	INTR_RECURSE_ENTRY;						\
	movq	%rsp,test_tf

/* void test_handle(void (*stub)(void)): a direct interrupt. */
	.globl	test_handle
test_handle:
	SAVE
	movq	%rdi,%rax
	HWFRAME
	jmp	*%rax

/* void test_resume(void (*stub)(void)): a deferred one, from Xdoreti(). */
	.globl	test_resume
test_resume:
	SAVE
	movq	%rdi,%rax
	HWFRAME
	movl	$TEST_LEVEL,%ebx
	jmp	*%rax

/* void test_recurse(void): a deferred one, from splx(). */
	.globl	test_recurse
test_recurse:
	SAVE
	subq	$8,%rsp
	movl	$TEST_LEVEL,%edi
	call	Xspllower
	ud2

/* void test_misaligned(void (*func)(void)): call it 8 bytes off the ABI. */
	.globl	test_misaligned
test_misaligned:
	call	*%rdi
	ret

	.section .note.GNU-stack,"",@progbits
