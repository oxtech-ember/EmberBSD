/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NOUVEAU_MEM_HOST_H_
#define _EMBERBSD_NOUVEAU_MEM_HOST_H_
#include <drm/ttm/ttm_bo.h>
#include <nvif/mem.h>
#include <nvif/vmm.h>
struct ttm_tt;

struct nouveau_mem {
	struct ttm_resource base;
	struct nvif_mem mem;
	struct nvif_vma vma[2];
	struct nouveau_drm *drm;
	u8 comp;
	u8 kind;
};

static inline struct nouveau_mem *
nouveau_mem(struct ttm_resource *resource)
{
	return container_of(resource, struct nouveau_mem, base);
}

int nouveau_mem_new(struct nouveau_drm *drm, u8 kind, u8 comp, struct
    ttm_resource **res);
void nouveau_mem_del(struct ttm_resource_manager *man, struct ttm_resource
    *reg);
bool nouveau_mem_intersects(struct ttm_resource *res, const struct ttm_place
    *place, size_t size);
bool nouveau_mem_compatible(struct ttm_resource *res, const struct ttm_place
    *place, size_t size);
int nouveau_mem_vram(struct ttm_resource *reg, bool contig, u8 page);
int nouveau_mem_host(struct ttm_resource *reg, struct ttm_tt *tt);
void nouveau_mem_fini(struct nouveau_mem *mem);
int nouveau_mem_map(struct nouveau_mem *mem, struct nvif_vmm *vmm, struct
    nvif_vma *vma);

#endif
