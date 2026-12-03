/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_VMM_HOST_H_
#define _EMBERBSD_NVIF_VMM_HOST_H_
#include <nvif/object.h>
struct nvif_mem;
struct nvif_mmu;

enum nvif_vmm_type { UNMANAGED, MANAGED, RAW };
enum nvif_vmm_get { ADDR, PTES, LAZY };

struct nvif_vma {
	u64 addr;
	u64 size;
};

struct ember_nvif_vmm_page {
	u8 shift;
	bool comp;
	bool host;
	bool sparse;
	bool vram;
};

struct nvif_vmm {
	struct nvif_object object;
	struct ember_nvif_vmm_page *page;
	int page_nr;
	u64 limit;
	u64 start;
};

int nvif_vmm_ctor(struct nvif_mmu *mmu, const char *name, s32 oclass, enum
    nvif_vmm_type type, u64 addr, u64 size, void *argv, u32 argc, struct
    nvif_vmm *vmm);
void nvif_vmm_dtor(struct nvif_vmm *vmm);
int nvif_vmm_get(struct nvif_vmm *vmm, enum nvif_vmm_get type, bool sparse, u8
    page, u8 align, u64 size, struct nvif_vma *vma);
void nvif_vmm_put(struct nvif_vmm *vmm, struct nvif_vma *vma);
int nvif_vmm_map(struct nvif_vmm *vmm, u64 addr, u64 size, void *argv, u32 argc,
    struct nvif_mem *mem, u64 offset);
int nvif_vmm_unmap(struct nvif_vmm *vmm, u64 addr);
int nvif_vmm_raw_get(struct nvif_vmm *vmm, u64 addr, u64 size, u8 shift);
int nvif_vmm_raw_put(struct nvif_vmm *vmm, u64 addr, u64 size, u8 shift);
int nvif_vmm_raw_map(struct nvif_vmm *vmm, u64 addr, u64 size, u8 shift, void
    *argv, u32 argc, struct nvif_mem *mem, u64 offset);
int nvif_vmm_raw_unmap(struct nvif_vmm *vmm, u64 addr, u64 size, u8 shift, bool
    sparse);
int nvif_vmm_raw_sparse(struct nvif_vmm *vmm, u64 addr, u64 size, bool ref);

#endif
