/* SPDX-License-Identifier: BSD-2-Clause */
/* Types that amd64-intr-stack-contract.c shares with the stubs. */
#include <stddef.h>
#include <stdint.h>

#include "frame_regs.h"

#define	TEST_LEVEL		2
#define	TEST_ASTFLT		3
#define	TEST_IREENT_MAGIC	0x18041969

#define	tf(reg, REG, idx)	uint64_t tf_##reg;
struct test_trapframe {
	_FRAME_REG(tf, tf)
};
#undef tf

struct test_intrframe {
	uint64_t if_ppl;
	struct test_trapframe if_tf;
};

struct test_handler {
	int (*ih_fun)(void *, void *);
	void *ih_arg;
	struct test_handler *ih_next;
	int ih_level;
};

struct test_source {
	struct test_handler *is_handlers;
	void (*is_recurse)(void);
	uint64_t is_evcnt;
	int is_maxlevel, is_mask_count;
};
