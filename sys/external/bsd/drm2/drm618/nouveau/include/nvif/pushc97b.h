/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_NVIF_PUSHC97B_H_
#define _EMBERBSD_NVIF_PUSHC97B_H_
#include <nvif/push.h>
#include <nvhw/class/clc97b.h>

/*
 * Method header of a display channel push buffer (class NVC97B).  It has no
 * subchannel.  The method name of PUSH_MTHD() gives only the address.
 */
static inline u32
ember_nvc97b_packet(u32 opcode, u32 method, u32 count)
{
	u32 word = NVVAL_X(NVC97B_DMA_OPCODE, opcode);

	word |= NVVAL_X(NVC97B_DMA_METHOD_COUNT, count);
	return word | NVVAL_X(NVC97B_DMA_METHOD_OFFSET, method >> 2);
}

#define PUSH_MTHD_INC 4:4
#define PUSH_MTHD_HDR(p, c, m, n) do {					\
	PUSH_ASSERT(((m) & ~DRF_SMASK(NVC97B_DMA_METHOD_OFFSET)) == 0, "mthd");	\
	PUSH_ASSERT(((n) & ~DRF_MASK(NVC97B_DMA_METHOD_COUNT)) == 0, "count");	\
	PUSH_DATA__((p), ember_nvc97b_packet(NVC97B_DMA_OPCODE_METHOD,	\
	    (m), (n)), " incr mthd 0x%04x size %d - %s", (u32)(m), (u32)(n),	\
	    __func__);							\
} while (0)

#endif
