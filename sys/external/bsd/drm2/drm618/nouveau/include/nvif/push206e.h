/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_PUSH206E_H_
#define _EMBERBSD_NVIF_PUSH206E_H_
#include <nvif/push006c.h>
#include <nvhw/class/cl206e.h>

static inline u32
ember_nv206e_call(u64 offset)
{
	u32 word = NVVAL(NV206E, DMA, CALL_OFFSET, offset / 4);
	return word | NVDEF(NV206E, DMA, OPCODE2, CALL);
}

#define PUSH_CALL(p, offset) do {					\
	PUSH_ASSERT(((offset) & ~0xffffffffcULL) == 0, "offset");	\
	PUSH_DATA__((p), ember_nv206e_call(offset), " call 0x%08x - %s",	\
	    (u32)(offset), __func__);					\
} while (0)
#endif
