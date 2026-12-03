/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_MEM_HOST_H_
#define _EMBERBSD_NVIF_MEM_HOST_H_
#include <nvif/mmu.h>

struct nvif_mem {
	struct nvif_object object;
	u64 size;
	u64 addr;
	u8 page;
	u8 type;
};

int nvif_mem_ctor_type(struct nvif_mmu *mmu, const char *name, s32 oclass, int
    type, u8 page, u64 size, void *argv, u32 argc, struct nvif_mem *mem);
int nvif_mem_ctor(struct nvif_mmu *mmu, const char *name, s32 oclass, u8 type,
    u8 page, u64 size, void *argv, u32 argc, struct nvif_mem *mem);
void nvif_mem_dtor(struct nvif_mem *mem);
int nvif_mem_ctor_map(struct nvif_mmu *mmu, const char *name, u8 type, u64 size,
    struct nvif_mem *mem);

#endif
