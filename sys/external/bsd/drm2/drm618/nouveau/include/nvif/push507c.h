/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_NVIF_PUSH507C_H_
#define _EMBERBSD_NVIF_PUSH507C_H_
#include <nvif/push.h>
#include <nvhw/class/cl507c.h>

/*
 * Method header of a display channel push buffer (class NV507C).  It has no
 * subchannel.  The method name of PUSH_MTHD() gives only the address.
 */
static inline u32
ember_nv507c_packet(u32 opcode, u32 method, u32 count)
{
	u32 word = NVVAL_X(NV507C_DMA_OPCODE, opcode);

	word |= NVVAL_X(NV507C_DMA_METHOD_COUNT, count);
	return word | NVVAL_X(NV507C_DMA_METHOD_OFFSET, method >> 2);
}

#define PUSH_MTHD_INC 4:4
#define PUSH_MTHD_HDR(p, c, m, n) do {					\
	PUSH_ASSERT(((m) & ~DRF_SMASK(NV507C_DMA_METHOD_OFFSET)) == 0, "mthd");	\
	PUSH_ASSERT(((n) & ~DRF_MASK(NV507C_DMA_METHOD_COUNT)) == 0, "count");	\
	PUSH_DATA__((p), ember_nv507c_packet(NV507C_DMA_OPCODE_METHOD,	\
	    (m), (n)), " incr mthd 0x%04x size %d - %s", (u32)(m), (u32)(n),	\
	    __func__);							\
} while (0)

/* Continue at the byte offset in the push buffer. */
#define PUSH_JUMP(p, offset) do {					\
	PUSH_ASSERT(((offset) & ~DRF_SMASK(NV507C_DMA_JUMP_OFFSET)) == 0,	\
	    "offset");							\
	PUSH_DATA__((p), NVDEF(NV507C, DMA, OPCODE, JUMP) |		\
	    NVVAL_X(NV507C_DMA_JUMP_OFFSET, (offset) >> 2),		\
	    " jump 0x%04x - %s", (u32)(offset), __func__);		\
} while (0)

#endif
