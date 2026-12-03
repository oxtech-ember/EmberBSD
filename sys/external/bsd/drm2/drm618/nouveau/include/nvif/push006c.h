/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_PUSH006C_H_
#define _EMBERBSD_NVIF_PUSH006C_H_
#include <nvif/push.h>
#include <nvhw/class/cl006c.h>

#ifndef PUSH006C_SUBC
#define PUSH006C_SUBC_NV06E	0
#define PUSH006C_SUBC_NV176E	0
#define PUSH006C_SUBC_NV826F	0
#define PUSH006C_SUBC_NV042	0
#define PUSH006C_SUBC_NV062	0
#define PUSH006C_SUBC_NV019	0
#define PUSH006C_SUBC_NV043	0
#define PUSH006C_SUBC_NV044	0
#define PUSH006C_SUBC_NV_SW	1
#define PUSH006C_SUBC_NV05F	2
#define PUSH006C_SUBC_NV09F	2
#define PUSH006C_SUBC_NV04A	3
#define PUSH006C_SUBC_NV502D	3
#define PUSH006C_SUBC_NV039	4
#define PUSH006C_SUBC_NV5039	4
#define PUSH006C_SUBC_NV85B5	4
#define PUSH006C_SUBC_NV74C1	4
#endif

static inline u32
ember_nv06c_packet(u32 opcode, u32 subchannel, u32 method, u32 count)
{
	u32 word = NVVAL_X(NV06C_OPCODE, opcode);

	word |= NVVAL_X(NV06C_METHOD_COUNT, count);
	word |= NVVAL_X(NV06C_METHOD_SUBCHANNEL, subchannel);
	return word | NVVAL_X(NV06C_METHOD_ADDRESS, method / 4);
}

#define EMBER_NV06C_HEADER(p, op, label, slot, address, count) do {	   \
	PUSH_ASSERT(((slot) & ~DRF_MASK(NV06C_METHOD_SUBCHANNEL)) == 0, "subc"); \
	PUSH_ASSERT(((address) & ~DRF_SMASK(NV06C_METHOD_ADDRESS)) == 0, "mthd"); \
	PUSH_ASSERT(((count) & ~DRF_MASK(NV06C_METHOD_COUNT)) == 0, "count"); \
	PUSH_DATA__((p), ember_nv06c_packet(NV06C_OPCODE_##op,		  \
	    (slot), (address), (count)),				   \
	    " " label " subc %d mthd 0x%04x size %d - %s",		   \
	    (u32)(slot), (u32)(address), (u32)(count), __func__);		   \
} while (0)

#define PUSH_MTHD_INC 4:4
#define PUSH_MTHD_HDR(p, c, m, n) \
	EMBER_NV06C_HEADER(p, METHOD, "incr", PUSH006C_SUBC_##c, m, n)
#define PUSH_NINC_INC 0:0
#define PUSH_NINC_HDR(p, c, m, n) \
	EMBER_NV06C_HEADER(p, NONINC_METHOD, "ninc", PUSH006C_SUBC_##c, m, n)

static inline u32
ember_nv06c_jump(u64 offset)
{
	u32 opcode = NVVAL_X(NV06C_OPCODE, NV06C_OPCODE_JUMP);
	return opcode | NVVAL_X(NV06C_JUMP_OFFSET, offset / 4);
}

#define PUSH_JUMP(p, offset) do {					 \
	PUSH_ASSERT(((offset) & ~0x1fffffffcULL) == 0, "offset");	 \
	PUSH_DATA__((p), ember_nv06c_jump(offset), " jump 0x%08x - %s",	 \
	    (u32)(offset), __func__);					 \
} while (0)
#endif
