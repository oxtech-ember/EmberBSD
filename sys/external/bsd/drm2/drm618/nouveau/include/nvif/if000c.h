/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_WIRE_IF000C_H_
#define _EMBERBSD_NVIF_WIRE_IF000C_H_
#include <linux/types.h>
#define NVIF_VMM_V0_TYPE_UNMANAGED 0
#define NVIF_VMM_V0_TYPE_MANAGED 1
#define NVIF_VMM_V0_TYPE_RAW 2
#define NVIF_VMM_V0_PAGE 0
#define NVIF_VMM_V0_GET 1
#define NVIF_VMM_V0_PUT 2
#define NVIF_VMM_V0_MAP 3
#define NVIF_VMM_V0_UNMAP 4
#define NVIF_VMM_V0_PFNMAP 5
#define NVIF_VMM_V0_PFNCLR 6
#define NVIF_VMM_V0_RAW 7
#define NVIF_VMM_GET_V0_ADDR 0
#define NVIF_VMM_GET_V0_PTES 1
#define NVIF_VMM_GET_V0_LAZY 2
#define NVIF_VMM_RAW_V0_GET 0
#define NVIF_VMM_RAW_V0_PUT 1
#define NVIF_VMM_RAW_V0_MAP 2
#define NVIF_VMM_RAW_V0_UNMAP 3
#define NVIF_VMM_RAW_V0_SPARSE 4
#define NVIF_VMM_V0_MTHD(op) (0x80 + (op))
#define NVIF_VMM_PFNMAP_V0_ADDR (~0xfffULL)
#define NVIF_VMM_PFNMAP_V0_ADDR_SHIFT 12
#define NVIF_VMM_PFNMAP_V0_APER (0xfULL << 4)
#define NVIF_VMM_PFNMAP_V0_HOST 0ULL
#define NVIF_VMM_PFNMAP_V0_VRAM (1ULL << 4)
#define NVIF_VMM_PFNMAP_V0_A (1ULL << 2)
#define NVIF_VMM_PFNMAP_V0_W (1ULL << 1)
#define NVIF_VMM_PFNMAP_V0_V (1ULL << 0)
#define NVIF_VMM_PFNMAP_V0_NONE 0ULL

struct nvif_vmm_v0 {
	__u8 version;
	__u8 page_nr;
	__u8 type;
	__u8 pad03[5];
	__u64 addr;
	__u64 size;
	__u8 data[];
};

struct nvif_vmm_page_v0 {
	__u8 version;
	__u8 index;
	__u8 shift;
	__u8 sparse;
	__u8 vram;
	__u8 host;
	__u8 comp;
	__u8 pad07[1];
};

struct nvif_vmm_get_v0 {
	__u8 version;
	__u8 type;
	__u8 sparse;
	__u8 page;
	__u8 align;
	__u8 pad05[3];
	__u64 size;
	__u64 addr;
};

struct nvif_vmm_put_v0 {
	__u8 version;
	__u8 pad01[7];
	__u64 addr;
};

struct nvif_vmm_map_v0 {
	__u8 version;
	__u8 pad01[7];
	__u64 addr;
	__u64 size;
	__u64 memory;
	__u64 offset;
	__u8 data[];
};

struct nvif_vmm_unmap_v0 {
	__u8 version;
	__u8 pad01[7];
	__u64 addr;
};

struct nvif_vmm_raw_v0 {
	__u8 version;
	__u8 op;
	__u8 sparse;
	__u8 ref;
	__u8 shift;
	__u32 argc;
	__u8 pad01[7];
	__u64 addr;
	__u64 size;
	__u64 offset;
	__u64 memory;
	__u64 argv;
};

struct nvif_vmm_pfnmap_v0 {
	__u8 version;
	__u8 page;
	__u8 pad02[6];
	__u64 addr;
	__u64 size;
	__u64 phys[];
};

struct nvif_vmm_pfnclr_v0 {
	__u8 version;
	__u8 pad01[7];
	__u64 addr;
	__u64 size;
};

#endif
