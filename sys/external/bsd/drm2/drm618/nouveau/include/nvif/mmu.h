/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_MMU_HOST_H_
#define _EMBERBSD_NVIF_MMU_HOST_H_
#include <nvif/object.h>

#define NVIF_MEM_VRAM      (1U << 0)
#define NVIF_MEM_HOST      (1U << 1)
#define NVIF_MEM_COMP      (1U << 2)
#define NVIF_MEM_DISP      (1U << 3)
#define NVIF_MEM_KIND      (1U << 4)
#define NVIF_MEM_MAPPABLE  (1U << 5)
#define NVIF_MEM_COHERENT  (1U << 6)
#define NVIF_MEM_UNCACHED  (1U << 7)

struct ember_nvif_heap {
	u64 size;
};

struct ember_nvif_memory_type {
	u8 heap;
	u8 type;
};

/* Decoded capabilities. nvif/mmu.c reads the firmware-facing versioned records. */
struct nvif_mmu {
	struct nvif_object object;
	struct ember_nvif_heap *heap;
	struct ember_nvif_memory_type *type;
	u8 *kind;
	s32 mem;
	u16 kind_nr;
	u8 heap_nr;
	u8 type_nr;
	u8 dmabits;
	u8 kind_inv;
};

static inline bool
nvif_mmu_kind_valid(struct nvif_mmu *mmu, u8 kind)
{
	return kind == 0 || (kind < mmu->kind_nr && mmu->kind[kind] != mmu->kind_inv);
}

static inline int
nvif_mmu_type(struct nvif_mmu *mmu, u8 required)
{
	for (unsigned index = 0; index < mmu->type_nr; index++) {
		u8 available = mmu->type[index].type;
		if ((available & required) == required)
			return (int)index;
	}
	return -EINVAL;
}

int nvif_mmu_ctor(struct nvif_object *parent, const char *name, s32 oclass,
    struct nvif_mmu *mmu);
void nvif_mmu_dtor(struct nvif_mmu *mmu);

#endif
