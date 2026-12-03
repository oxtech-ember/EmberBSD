/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_PUSH906F_H_
#define _EMBERBSD_NVIF_PUSH906F_H_
#include <nvif/push.h>
#include <nvhw/class/cl906f.h>

#ifndef PUSH906F_SUBC
#define PUSH906F_SUBC_NV906F	0
#define PUSH906F_SUBC_NVC36F	0
#define PUSH906F_SUBC_NV902D	3
#define PUSH906F_SUBC_NV9039	4
#define PUSH906F_SUBC_NV90B5	4
#define PUSH906F_SUBC_NVA0B5	4
#endif

static inline u32
ember_nv906f_packet(u32 opcode, u32 subchannel, u32 method, u32 count)
{
	u32 word = opcode | NVVAL(NV906F, DMA, METHOD_SUBCHANNEL, subchannel);

	word |= NVVAL(NV906F, DMA, METHOD_ADDRESS, method / 4);
	return word | NVVAL(NV906F, DMA, METHOD_COUNT, count);
}

#define EMBER_NV906F_HEADER(p, op, label, field, slot, address, count) do { \
	PUSH_ASSERT(((slot) & ~DRF_MASK(NV906F_DMA_METHOD_SUBCHANNEL)) == 0, "subc"); \
	PUSH_ASSERT(((address) & ~(DRF_MASK(NV906F_DMA_METHOD_ADDRESS) << 2)) == 0, "mthd"); \
	PUSH_ASSERT(((count) & ~DRF_MASK(NV906F_DMA_METHOD_COUNT)) == 0, "count/immd"); \
	PUSH_DATA__((p), ember_nv906f_packet(NVDEF(NV906F, DMA, SEC_OP, op), \
	    (slot), (address), (count)),					    \
	    " " label " subc %d mthd 0x%04x " field " - %s",		    \
	    (u32)(slot), (u32)(address), (u32)(count), __func__);		    \
} while (0)

#define PUSH_MTHD_INC 4:4
#define PUSH_MTHD_HDR(p, c, m, n) \
	EMBER_NV906F_HEADER(p, INC_METHOD, "incr", "size %d", PUSH906F_SUBC_##c, m, n)
#define PUSH_NINC_INC 0:0
#define PUSH_NINC_HDR(p, c, m, n) \
	EMBER_NV906F_HEADER(p, NON_INC_METHOD, "ninc", "size %d", PUSH906F_SUBC_##c, m, n)
#define PUSH_IMMD_HDR(p, c, m, n) \
	EMBER_NV906F_HEADER(p, IMMD_DATA_METHOD, "immd", "data 0x%04x", PUSH906F_SUBC_##c, m, n)
#define PUSH_1INC_INC 4:0
#define PUSH_1INC_HDR(p, c, m, n) \
	EMBER_NV906F_HEADER(p, ONE_INC, "oinc", "size %d", PUSH906F_SUBC_##c, m, n)
#endif
