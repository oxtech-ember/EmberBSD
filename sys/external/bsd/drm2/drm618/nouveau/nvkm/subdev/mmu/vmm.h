/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_VMM_HOST_INTERFACE_H_
#define _EMBERBSD_NVKM_VMM_HOST_INTERFACE_H_

#include <subdev/mmu/priv.h>
#include <core/memory.h>
#include <subdev/fb.h>
#include <nvif/if000c.h>

struct nvkm_vmm_map;
struct nvkm_vmm_pt;

/* Page-table state belongs to the host. The provider encodes the GPU PTEs. */
struct nvkm_vmm_pt {
	struct nvkm_vmm_pt **pde;
	struct nvkm_mmu_pt *pt[2];
	u32 refs[2];
	u8 page;
	bool sparse;
	u8 pte[];
};

#define NVKM_VMM_PDE_INVALID(entry) IS_ERR_OR_NULL(entry)
#define NVKM_VMM_PDE_SPARSED(entry) IS_ERR(entry)
#define NVKM_VMM_PDE_SPARSE ERR_PTR(-EBUSY)
#define NVKM_VMM_PTE_SPARSE (1U << 7)
#define NVKM_VMM_PTE_VALID (1U << 6)
#define NVKM_VMM_PTE_SPTES ((1U << 6) - 1)

typedef void (*nvkm_vmm_pxe_func)(struct nvkm_vmm *, struct nvkm_mmu_pt *, u32, u32);
typedef void (*nvkm_vmm_pde_func)(struct nvkm_vmm *, struct nvkm_vmm_pt *, u32);
typedef void (*nvkm_vmm_pte_func)(struct nvkm_vmm *, struct nvkm_mmu_pt *,
    u32, u32, struct nvkm_vmm_map *);

struct nvkm_vmm_desc_func {
	nvkm_vmm_pde_func pde;
	nvkm_vmm_pxe_func invalid;
	nvkm_vmm_pxe_func unmap;
	nvkm_vmm_pxe_func sparse;
	nvkm_vmm_pte_func mem;
	nvkm_vmm_pte_func dma;
	nvkm_vmm_pte_func sgl;
	nvkm_vmm_pte_func pfn;
	nvkm_vmm_pxe_func pfn_unmap;
	bool (*pfn_clear)(struct nvkm_vmm *, struct nvkm_mmu_pt *, u32, u32);
};

enum ember_nvkm_pt_level {
	PGD,
	PGT,
	SPT,
	LPT
};

struct nvkm_vmm_desc {
	enum ember_nvkm_pt_level type;
	u8 bits;
	u8 size;
	u32 align;
	const struct nvkm_vmm_desc_func *func;
};

struct nvkm_vmm_page {
	u8 shift;
	const struct nvkm_vmm_desc *desc;
	u8 type;
};

#define NVKM_VMM_PAGE_SPARSE (1U << 0)
#define NVKM_VMM_PAGE_VRAM   (1U << 1)
#define NVKM_VMM_PAGE_HOST   (1U << 2)
#define NVKM_VMM_PAGE_COMP   (1U << 3)
#define NVKM_VMM_PAGE_Sxxx   NVKM_VMM_PAGE_SPARSE
#define NVKM_VMM_PAGE_xVxx   NVKM_VMM_PAGE_VRAM
#define NVKM_VMM_PAGE_xxHx   NVKM_VMM_PAGE_HOST
#define NVKM_VMM_PAGE_SVxx   (NVKM_VMM_PAGE_Sxxx | NVKM_VMM_PAGE_xVxx)
#define NVKM_VMM_PAGE_SxHx   (NVKM_VMM_PAGE_Sxxx | NVKM_VMM_PAGE_xxHx)
#define NVKM_VMM_PAGE_xVHx   (NVKM_VMM_PAGE_xVxx | NVKM_VMM_PAGE_xxHx)
#define NVKM_VMM_PAGE_SVHx   (NVKM_VMM_PAGE_Sxxx | NVKM_VMM_PAGE_xVHx)
#define NVKM_VMM_PAGE_xVxC   (NVKM_VMM_PAGE_xVxx | NVKM_VMM_PAGE_COMP)
#define NVKM_VMM_PAGE_SVxC   (NVKM_VMM_PAGE_SVxx | NVKM_VMM_PAGE_COMP)
#define NVKM_VMM_PAGE_xxHC   (NVKM_VMM_PAGE_xxHx | NVKM_VMM_PAGE_COMP)
#define NVKM_VMM_PAGE_SxHC   (NVKM_VMM_PAGE_SxHx | NVKM_VMM_PAGE_COMP)

struct nvkm_vmm_func {
	int (*join)(struct nvkm_vmm *, struct nvkm_memory *);
	void (*part)(struct nvkm_vmm *, struct nvkm_memory *);
	void (*flush)(struct nvkm_vmm *, int);
	void (*invalidate_pdb)(struct nvkm_vmm *, u64);
	int (*mthd)(struct nvkm_vmm *, struct nvkm_client *, u32, void *, u32);
	int (*aper)(enum nvkm_memory_target);
	int (*valid)(struct nvkm_vmm *, void *, u32, struct nvkm_vmm_map *);
	int (*valid2)(struct nvkm_vmm *, bool, bool, u8, u8, struct nvkm_vmm_map *);
	u64 page_block;
	const struct nvkm_vmm_page page[];
};

struct nvkm_vmm_join {
	struct list_head head;
	struct nvkm_memory *inst;
};

#define NVKM_VMM_PFN_ADDR       NVIF_VMM_PFNMAP_V0_ADDR
#define NVKM_VMM_PFN_ADDR_SHIFT NVIF_VMM_PFNMAP_V0_ADDR_SHIFT
#define NVKM_VMM_PFN_APER       NVIF_VMM_PFNMAP_V0_APER
#define NVKM_VMM_PFN_HOST       NVIF_VMM_PFNMAP_V0_HOST
#define NVKM_VMM_PFN_VRAM       NVIF_VMM_PFNMAP_V0_VRAM
#define NVKM_VMM_PFN_A          NVIF_VMM_PFNMAP_V0_A
#define NVKM_VMM_PFN_W          NVIF_VMM_PFNMAP_V0_W
#define NVKM_VMM_PFN_V          NVIF_VMM_PFNMAP_V0_V
#define NVKM_VMM_PFN_NONE       NVIF_VMM_PFNMAP_V0_NONE

static inline bool
ember_vmm_contains(u64 addr, u64 size, u64 region_addr, u64 region_size)
{
	return addr >= region_addr && size <= region_size &&
	    addr - region_addr <= region_size - size;
}

static inline bool
nvkm_vmm_in_managed_range(struct nvkm_vmm *vmm, u64 addr, u64 size)
{
	return ember_vmm_contains(addr, size, vmm->managed.p.addr, vmm->managed.p.size) ||
	    ember_vmm_contains(addr, size, vmm->managed.n.addr, vmm->managed.n.size);
}

#define VMM_PRINT(level, state, method, fmt, ...) do {			    \
	struct nvkm_vmm *_state = (state);				    \
	if (CONFIG_NOUVEAU_DEBUG >= (level) && _state->debug >= (level))	    \
		nvkm_printk_(&_state->mmu->subdev, 0, method, "%s: " fmt "\n", \
		    _state->name, ##__VA_ARGS__);				   \
} while (0)
#define VMM_DEBUG(v, fmt, ...) VMM_PRINT(NV_DBG_DEBUG, v, info, fmt, ##__VA_ARGS__)
#define VMM_TRACE(v, fmt, ...) VMM_PRINT(NV_DBG_TRACE, v, info, fmt, ##__VA_ARGS__)
#define VMM_SPAM(v, fmt, ...) VMM_PRINT(NV_DBG_SPAM, v, dbg, fmt, ##__VA_ARGS__)

enum ember_vmm_map_source {
	EMBER_VMM_VRAM,
	EMBER_VMM_DMA_PAGES,
	EMBER_VMM_SCATTERLIST
};

typedef void (*ember_vmm_emit_ptes)(struct nvkm_vmm *, struct nvkm_mmu_pt *,
    u32, u32, struct nvkm_vmm_map *, u64);

static inline void
ember_vmm_map_iter(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *table, u32 *index,
    u32 *pending, struct nvkm_vmm_map *map, ember_vmm_emit_ptes emit,
    enum ember_vmm_map_source source)
{
	nvkm_kmap(table->memory);
	while (*pending != 0) {
		u64 addr, size, room;
		u32 chunk;

		switch (source) {
		case EMBER_VMM_VRAM:
			addr = (u64)map->mem->offset << NVKM_RAM_MM_SHIFT;
			size = (u64)map->mem->length << NVKM_RAM_MM_SHIFT;
			break;
		case EMBER_VMM_DMA_PAGES:
			addr = *map->dma;
			size = PAGE_SIZE;
			break;
		case EMBER_VMM_SCATTERLIST:
			addr = sg_dma_address(map->sgl);
			size = sg_dma_len(map->sgl);
			break;
		}

		addr += map->off;
		room = (size - map->off) >> map->page->shift;
		if (room > *pending) {
			chunk = *pending;
			map->off += (u64)chunk << map->page->shift;
		} else {
			chunk = (u32)room;
			map->off = 0;
			switch (source) {
			case EMBER_VMM_VRAM:
				map->mem = map->mem->next;
				break;
			case EMBER_VMM_DMA_PAGES:
				map->dma++;
				break;
			case EMBER_VMM_SCATTERLIST:
				map->sgl = sg_next(map->sgl);
				break;
			}
		}

		VMM_SPAM(vmm, "ITER %08x %08x PTE(s)", *index, chunk);
		emit(vmm, table, *index, chunk, map, addr);
		*index += chunk;
		*pending -= chunk;
	}
	nvkm_done(table->memory);
}

#define VMM_MAP_ITER_MEM(v, pt, index, n, map, emit) \
	ember_vmm_map_iter(v, pt, &(index), &(n), map, emit, EMBER_VMM_VRAM)
#define VMM_MAP_ITER_DMA(v, pt, index, n, map, emit) \
	ember_vmm_map_iter(v, pt, &(index), &(n), map, emit, EMBER_VMM_DMA_PAGES)
#define VMM_MAP_ITER_SGL(v, pt, index, n, map, emit) \
	ember_vmm_map_iter(v, pt, &(index), &(n), map, emit, EMBER_VMM_SCATTERLIST)

static inline void
ember_vmm_write32(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset, u32 value)
{
	VMM_SPAM(vmm, "   %010llx %08x", (u64)pt->addr + offset, value);
	nvkm_wo32(pt->memory, pt->base + offset, value);
}

static inline void
ember_vmm_fill32(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset,
    u32 value, u32 count)
{
	VMM_SPAM(vmm, "   %010llx %08x %08x", (u64)pt->addr + offset, value, count);
	nvkm_fo32(pt->memory, pt->base + offset, value, count);
}

static inline void
ember_vmm_write64(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset, u64 value)
{
	VMM_SPAM(vmm, "   %010llx %016llx", (u64)pt->addr + offset, value);
	nvkm_wo64(pt->memory, pt->base + offset, value);
}

static inline void
ember_vmm_fill64(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset,
    u64 value, u32 count)
{
	VMM_SPAM(vmm, "   %010llx %016llx %08x", (u64)pt->addr + offset, value, count);
	nvkm_fo64(pt->memory, pt->base + offset, value, count);
}

static inline void
ember_vmm_write128(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset,
    u64 low, u64 high)
{
	VMM_SPAM(vmm, "   %010llx %016llx%016llx", (u64)pt->addr + offset, high, low);
	nvkm_wo64(pt->memory, pt->base + offset, low);
	nvkm_wo64(pt->memory, pt->base + offset + 8, high);
}

static inline void
ember_vmm_fill128(struct nvkm_mmu_pt *pt, struct nvkm_vmm *vmm, u32 offset,
    u64 low, u64 high, u32 count)
{
	VMM_SPAM(vmm, "   %010llx %016llx%016llx %08x",
	    (u64)pt->addr + offset, high, low, count);
	nvkm_kmap(pt->memory);
	for (u32 record = 0; record < count; record++) {
		nvkm_wo64(pt->memory, pt->base + offset, low);
		nvkm_wo64(pt->memory, pt->base + offset + 8, high);
		offset += 16;
	}
	nvkm_done(pt->memory);
}

#define VMM_WO032 ember_vmm_write32
#define VMM_FO032 ember_vmm_fill32
#define VMM_WO064 ember_vmm_write64
#define VMM_FO064 ember_vmm_fill64
#define VMM_WO128 ember_vmm_write128
#define VMM_FO128 ember_vmm_fill128

extern const struct nvkm_vmm_desc_func gf100_vmm_pgd;
extern const struct nvkm_vmm_desc_func gf100_vmm_pgt;
extern const struct nvkm_vmm_desc nv50_vmm_desc_12[];
extern const struct nvkm_vmm_desc nv50_vmm_desc_16[];
extern const struct nvkm_vmm_desc gk104_vmm_desc_16_12[];
extern const struct nvkm_vmm_desc gk104_vmm_desc_16_16[];
extern const struct nvkm_vmm_desc gk104_vmm_desc_17_12[];
extern const struct nvkm_vmm_desc gk104_vmm_desc_17_17[];
extern const struct nvkm_vmm_desc gm200_vmm_desc_16_12[];
extern const struct nvkm_vmm_desc gm200_vmm_desc_16_16[];
extern const struct nvkm_vmm_desc gm200_vmm_desc_17_12[];
extern const struct nvkm_vmm_desc gm200_vmm_desc_17_17[];
extern const struct nvkm_vmm_desc gp100_vmm_desc_12[];
extern const struct nvkm_vmm_desc gp100_vmm_desc_16[];
void gf100_vmm_pgd_pde(struct nvkm_vmm *vmm, struct nvkm_vmm_pt *pgd, u32 pdei);
void gf100_vmm_pgt_unmap(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *pt, u32 ptei,
    u32 ptes);
void gf100_vmm_pgt_mem(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *pt, u32 ptei,
    u32 ptes, struct nvkm_vmm_map *map);
void gf100_vmm_pgt_dma(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *pt, u32 ptei,
    u32 ptes, struct nvkm_vmm_map *map);
void gf100_vmm_pgt_sgl(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *pt, u32 ptei,
    u32 ptes, struct nvkm_vmm_map *map);
void gk104_vmm_lpt_invalid(struct nvkm_vmm *vmm, struct nvkm_mmu_pt *pt, u32
    ptei, u32 ptes);
int nvkm_vmm_new_(const struct nvkm_vmm_func *func, struct nvkm_mmu *mmu, u32
    hdr, bool managed, u64 addr, u64 size, struct lock_class_key *key, const
    char *name, struct nvkm_vmm **pvmm);
struct nvkm_vma * nvkm_vma_new(u64 addr, u64 size);
struct nvkm_vma * nvkm_vmm_node_search(struct nvkm_vmm *vmm, u64 addr);
struct nvkm_vma * nvkm_vmm_node_split(struct nvkm_vmm *vmm, struct nvkm_vma
    *vma, u64 addr, u64 size);
int nvkm_vmm_get_locked(struct nvkm_vmm *vmm, bool getref, bool mapref, bool
    sparse, u8 shift, u8 align, u64 size, struct nvkm_vma **pvma);
void nvkm_vmm_put_locked(struct nvkm_vmm *vmm, struct nvkm_vma *vma);
void nvkm_vmm_unmap_locked(struct nvkm_vmm *vmm, struct nvkm_vma *vma, bool
    pfn);
void nvkm_vmm_unmap_region(struct nvkm_vmm *vmm, struct nvkm_vma *vma);
int nvkm_vmm_raw_get(struct nvkm_vmm *vmm, u64 addr, u64 size, u8 refd);
void nvkm_vmm_raw_put(struct nvkm_vmm *vmm, u64 addr, u64 size, u8 refd);
void nvkm_vmm_raw_unmap(struct nvkm_vmm *vmm, u64 addr, u64 size, bool sparse,
    u8 refd);
int nvkm_vmm_raw_sparse(struct nvkm_vmm *vmm, u64 addr, u64 size, bool ref);
int nvkm_vmm_pfn_map(struct nvkm_vmm *vmm, u8 shift, u64 addr, u64 size, u64
    *pfn);
int nvkm_vmm_pfn_unmap(struct nvkm_vmm *vmm, u64 addr, u64 size);
struct nvkm_vma * nvkm_vma_tail(struct nvkm_vma *vma, u64 tail);
int nv04_vmm_new_(const struct nvkm_vmm_func *func, struct nvkm_mmu *mmu, u32
    pd_header, bool managed, u64 addr, u64 size, void *argv, u32 argc, struct
    lock_class_key *key, const char *name, struct nvkm_vmm **pvmm);
int nv04_vmm_valid(struct nvkm_vmm *vmm, void *argv, u32 argc, struct
    nvkm_vmm_map *map);
int nv50_vmm_join(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
void nv50_vmm_part(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
int nv50_vmm_valid(struct nvkm_vmm *vmm, void *argv, u32 argc, struct
    nvkm_vmm_map *map);
void nv50_vmm_flush(struct nvkm_vmm *vmm, int level);
int gf100_vmm_new_(const struct nvkm_vmm_func *func_16, const struct
    nvkm_vmm_func *func_17, struct nvkm_mmu *mmu, bool managed, u64 addr, u64
    size, void *argv, u32 argc, struct lock_class_key *key, const char *name,
    struct nvkm_vmm **pvmm);
int gf100_vmm_join_(struct nvkm_vmm *vmm, struct nvkm_memory *inst, u64 base);
int gf100_vmm_join(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
void gf100_vmm_part(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
int gf100_vmm_aper(enum nvkm_memory_target target);
int gf100_vmm_valid(struct nvkm_vmm *vmm, void *argv, u32 argc, struct
    nvkm_vmm_map *map);
void gf100_vmm_flush(struct nvkm_vmm *vmm, int depth);
void gf100_vmm_invalidate(struct nvkm_vmm *vmm, u32 type);
void gf100_vmm_invalidate_pdb(struct nvkm_vmm *vmm, u64 addr);
int gk20a_vmm_aper(enum nvkm_memory_target target);
int gm200_vmm_new_(const struct nvkm_vmm_func *func_16, const struct
    nvkm_vmm_func *func_17, struct nvkm_mmu *mmu, bool managed, u64 addr, u64
    size, void *argv, u32 argc, struct lock_class_key *key, const char *name,
    struct nvkm_vmm **pvmm);
int gm200_vmm_join_(struct nvkm_vmm *vmm, struct nvkm_memory *inst, u64 base);
int gm200_vmm_join(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
int gp100_vmm_new_(const struct nvkm_vmm_func *func, struct nvkm_mmu *mmu, bool
    managed, u64 addr, u64 size, void *argv, u32 argc, struct lock_class_key
    *key, const char *name, struct nvkm_vmm **pvmm);
int gp100_vmm_join(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
int gp100_vmm_valid(struct nvkm_vmm *vmm, void *argv, u32 argc, struct
    nvkm_vmm_map *map);
void gp100_vmm_flush(struct nvkm_vmm *vmm, int depth);
int gp100_vmm_mthd(struct nvkm_vmm *vmm, struct nvkm_client *client, u32 mthd,
    void *argv, u32 argc);
void gp100_vmm_invalidate_pdb(struct nvkm_vmm *vmm, u64 addr);
int gv100_vmm_join(struct nvkm_vmm *vmm, struct nvkm_memory *inst);
void tu102_vmm_flush(struct nvkm_vmm *vmm, int depth);
int nv04_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int nv41_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int nv44_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int nv50_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int mcp77_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gf100_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gk104_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gk20a_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gm200_vmm_new_fixed(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size,
    void *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gm200_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gm20b_vmm_new_fixed(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size,
    void *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gm20b_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gp100_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gp10b_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gv100_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int tu102_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);
int gh100_vmm_new(struct nvkm_mmu *mmu, bool managed, u64 addr, u64 size, void
    *argv, u32 argc, struct lock_class_key *key, const char *name, struct
    nvkm_vmm **pvmm);

#endif
