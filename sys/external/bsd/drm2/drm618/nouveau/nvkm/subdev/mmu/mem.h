/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_MEM_HOST_H_
#define _EMBERBSD_NVKM_MEM_HOST_H_
#include <subdev/mmu/priv.h>

int nvkm_mem_new_type(struct nvkm_mmu *mmu, int type, u8 page, u64 size, void
    *argv, u32 argc, struct nvkm_memory **pmemory);
int nvkm_mem_map_host(struct nvkm_memory *memory, void **pmap);
int nv04_mem_new(struct nvkm_mmu *mmu, int type, u8 page, u64 size, void *argv,
    u32 argc, struct nvkm_memory **pmemory);
int nv04_mem_map(struct nvkm_mmu *mmu, struct nvkm_memory *memory, void *argv,
    u32 argc, u64 *paddr, u64 *psize, struct nvkm_vma **pvma);
int nv50_mem_new(struct nvkm_mmu *mmu, int type, u8 page, u64 size, void *argv,
    u32 argc, struct nvkm_memory **pmemory);
int nv50_mem_map(struct nvkm_mmu *mmu, struct nvkm_memory *memory, void *argv,
    u32 argc, u64 *paddr, u64 *psize, struct nvkm_vma **pvma);
int gf100_mem_new(struct nvkm_mmu *mmu, int type, u8 page, u64 size, void *argv,
    u32 argc, struct nvkm_memory **pmemory);
int gf100_mem_map(struct nvkm_mmu *mmu, struct nvkm_memory *memory, void *argv,
    u32 argc, u64 *paddr, u64 *psize, struct nvkm_vma **pvma);

#endif
