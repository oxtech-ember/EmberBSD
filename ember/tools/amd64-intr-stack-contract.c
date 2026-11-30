/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Interrupt handlers on amd64 must get the stack alignment of the ABI.
 *
 * A handler keeps an AES key schedule on its stack and stores the first
 * round key with MOVAPS, as aesni_setenckey128() does.  With a misaligned
 * stack the store raises a protection fault.
 */
#include <sys/types.h>
#include <sys/wait.h>

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "amd64-intr-stack-offsets.h"

/* Per-CPU variables and the interrupt source of the stubs. */
void *cpu_ISOURCES[64];
uint64_t cpu_IUNMASK[16], cpu_IPENDING, cpu_IMASKED, cpu_NINTR;
uint8_t cpu_ILEVEL;
int cpu_IDEPTH;
void *local_apic_va;

uint64_t test_ppl, test_rsp, test_saved_rsp, test_tf;

#define	MISALIGNED	8

static struct test_source source;
static struct test_handler handlers[2];
static unsigned calls;

extern void Xhandle_test0(void), Xresume_test0(void), Xrecurse_test0(void);
extern void Xhandle_lapic_ltimer(void), Xhandle_x2apic_ltimer(void);
extern void Xresume_lapic_ltimer(void), Xrecurse_lapic_ltimer(void);
extern void Xhandle_lapic_ipi(void), Xhandle_x2apic_ipi(void);
extern void Xresume_lapic_ipi(void), Xrecurse_lapic_ipi(void);
extern void Xhandle_hyperv_hypercall(void), Xresume_hyperv_hypercall(void);
extern void Xrecurse_hyperv_hypercall(void);
extern void Xspllower(int);

void test_handle(void (*)(void));
void test_resume(void (*)(void));
void test_recurse(void);
void test_misaligned(void (*)(void));

void x86_ipi_handler(void);
void lapic_clockintr(void *, void *);
void hyperv_hypercall_intr(void *, void *);

/* union aes of sys/crypto/aes/aes.h */
union aes {
	uint32_t aes_rk[60];
	uint64_t aes_rk64[30];
} __attribute__((__aligned__(16)));

static __attribute__((__noinline__)) void
setenckey(union aes *enc)
{
	uintptr_t va = (uintptr_t)enc;

	/*
	 * Emulators need not fault.  Hide the pointer: the compiler folds
	 * the low bits of an aligned object to zero.
	 */
	__asm volatile("" : "+r"(va));
	if (va % 16 != 0)
		_exit(MISALIGNED);
	__asm volatile("movaps %%xmm0,(%0)" : : "r"(enc) : "memory");
}

static __attribute__((__noinline__)) int
aes_handler(void *arg, void *frame)
{
	union aes enc;

	(void)arg;
	(void)frame;
	__asm volatile("" : : "r"(&enc) : "memory");
	setenckey(&enc);
	calls++;
	return 1;
}

static int
frame_handler(void *arg, void *frame)
{
	const struct test_intrframe *f = frame;

	if (arg != &source || f->if_ppl != TEST_LEVEL ||
	    f->if_tf.tf_trapno != TEST_ASTFLT)
		_exit(3);
	return aes_handler(arg, frame);
}

void
x86_ipi_handler(void)
{
	(void)aes_handler(NULL, NULL);
}

void
lapic_clockintr(void *arg, void *frame)
{
	const struct test_intrframe *f = frame;

	if (arg != NULL || f->if_tf.tf_trapno != TEST_ASTFLT)
		_exit(3);
	(void)aes_handler(arg, frame);
}

void
hyperv_hypercall_intr(void *arg, void *frame)
{
	lapic_clockintr(NULL, frame);
	(void)arg;
}

static char apic_page[4096];

static void
setup(void (*recurse)(void), unsigned level)
{
	handlers[0] = (struct test_handler){ .ih_fun = frame_handler,
	    .ih_arg = &source, .ih_level = TEST_LEVEL + 1,
	    .ih_next = &handlers[1] };
	handlers[1] = handlers[0];
	handlers[1].ih_next = NULL;
	source = (struct test_source){ .is_handlers = handlers,
	    .is_maxlevel = TEST_LEVEL + 1, .is_recurse = recurse };
	local_apic_va = apic_page;
	cpu_ISOURCES[0] = &source;
	cpu_IPENDING = 1;
	cpu_IUNMASK[TEST_LEVEL] = ~(uint64_t)0;
	cpu_ILEVEL = level;
}

static int failures, checks;

/* Run one case in a child: a misaligned store ends it. */
static void
check(const char *name, void (*enter)(void (*)(void)), void (*stub)(void),
    unsigned want)
{
	int status;
	pid_t pid;

	checks++;
	fflush(stdout);
	if ((pid = fork()) == 0) {
		alarm(10);
		setup(stub, TEST_LEVEL);
		if (enter != NULL)
			enter(stub);
		else
			test_recurse();
		if (calls != want)
			_exit(4);
		if (test_ppl != TEST_LEVEL)
			_exit(5);
		/* Only the old level may be between Xdoreti and the frame. */
		if (enter != NULL && test_rsp != test_tf)
			_exit(6);
		if (test_rsp % 16 != 0)
			_exit(7);
		_exit(0);
	}
	if (pid == -1 || waitpid(pid, &status, 0) != pid) {
		perror("child");
		_exit(1);
	}
	if (WIFSIGNALED(status)) {
		printf("FAIL %s: signal %d\n", name, WTERMSIG(status));
		failures++;
	} else if (WEXITSTATUS(status) == MISALIGNED) {
		printf("FAIL %s: misaligned stack\n", name);
		failures++;
	} else if (WEXITSTATUS(status) != 0) {
		printf("FAIL %s: check %d\n", name, WEXITSTATUS(status));
		failures++;
	} else
		printf("ok   %s\n", name);
}

/* The handler must see a misaligned stack when there is one. */
static void
check_control(void)
{
	int status;
	pid_t pid;

	checks++;
	fflush(stdout);
	if ((pid = fork()) == 0) {
		alarm(10);
		test_misaligned(x86_ipi_handler);
		_exit(0);
	}
	if (pid == -1 || waitpid(pid, &status, 0) != pid) {
		perror("child");
		_exit(1);
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != MISALIGNED) {
		printf("FAIL control: misalignment not detected\n");
		failures++;
	} else
		printf("ok   control\n");
}

int
main(void)
{
	check_control();
	check("handle device", test_handle, Xhandle_test0, 2);
	check("resume device", test_resume, Xresume_test0, 2);
	check("recurse device", NULL, Xrecurse_test0, 2);
	check("handle lapic timer", test_handle, Xhandle_lapic_ltimer, 1);
	check("handle x2apic timer", test_handle, Xhandle_x2apic_ltimer, 1);
	check("resume lapic timer", test_resume, Xresume_lapic_ltimer, 1);
	check("recurse lapic timer", NULL, Xrecurse_lapic_ltimer, 1);
	check("handle lapic ipi", test_handle, Xhandle_lapic_ipi, 1);
	check("handle x2apic ipi", test_handle, Xhandle_x2apic_ipi, 1);
	check("resume lapic ipi", test_resume, Xresume_lapic_ipi, 1);
	check("recurse lapic ipi", NULL, Xrecurse_lapic_ipi, 1);
	check("handle hyperv", test_handle, Xhandle_hyperv_hypercall, 1);
	check("resume hyperv", test_resume, Xresume_hyperv_hypercall, 1);
	check("recurse hyperv", NULL, Xrecurse_hyperv_hypercall, 1);
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
