/* SPDX-License-Identifier: BSD-2-Clause */
/* Print the assembler constants for amd64-intr-stack-contract.S. */
#include <stdio.h>

#include "amd64-intr-stack-offsets.h"

#define	OFF(name, type, field)						\
	printf("#define\t%s\t%zu\n", name, offsetof(struct type, field))
#define	VAL(name)	printf("#define\t%s\t%d\n", #name, name)

int
main(void)
{
#define	reg(r, R, idx)	OFF("TF_" #R, test_trapframe, tf_##r);
#define	noreg(r, R, idx)
	_FRAME_REG(reg, noreg)
	OFF("TF_REGSIZE", test_trapframe, tf_trapno);
	OFF("IH_FUN", test_handler, ih_fun);
	OFF("IH_ARG", test_handler, ih_arg);
	OFF("IH_NEXT", test_handler, ih_next);
	OFF("IH_LEVEL", test_handler, ih_level);
	OFF("IS_HANDLERS", test_source, is_handlers);
	OFF("IS_RECURSE", test_source, is_recurse);
	OFF("IS_EVCNT", test_source, is_evcnt);
	OFF("IS_MAXLEVEL", test_source, is_maxlevel);
	OFF("IS_MASK_COUNT", test_source, is_mask_count);
	VAL(TEST_LEVEL);
	VAL(TEST_ASTFLT);
	VAL(TEST_IREENT_MAGIC);
	return 0;
}
