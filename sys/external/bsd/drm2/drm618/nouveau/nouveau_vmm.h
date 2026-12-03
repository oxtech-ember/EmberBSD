/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NOUVEAU_VMM_HOST_H_
#define _EMBERBSD_NOUVEAU_VMM_HOST_H_
#include <nvif/vmm.h>
struct nouveau_bo;
struct nouveau_mem;

struct nouveau_vmm {
	struct nvif_vmm vmm;
	struct nouveau_cli *cli;
	struct nouveau_svmm *svmm;
};

struct nouveau_vma {
	struct list_head head;
	u64 addr;
	struct nouveau_vmm *vmm;
	struct nouveau_mem *mem;
	struct nouveau_fence *fence;
	int refs;
};

struct nouveau_vma * nouveau_vma_find(struct nouveau_bo *nvbo, struct
    nouveau_vmm *vmm);
int nouveau_vma_new(struct nouveau_bo *nvbo, struct nouveau_vmm *vmm, struct
    nouveau_vma **pvma);
void nouveau_vma_del(struct nouveau_vma **pvma);
int nouveau_vma_map(struct nouveau_vma *vma, struct nouveau_mem *mem);
void nouveau_vma_unmap(struct nouveau_vma *vma);
int nouveau_vmm_init(struct nouveau_cli *cli, s32 oclass, struct nouveau_vmm
    *vmm);
void nouveau_vmm_fini(struct nouveau_vmm *vmm);

#endif
