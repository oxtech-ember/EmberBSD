/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_UMEM_HOST_H_
#define _EMBERBSD_NVKM_UMEM_HOST_H_
#include <core/object.h>
#include <subdev/mmu/mem.h>

struct nvkm_umem {
	struct list_head head;
	struct nvkm_object object;
	struct nvkm_mmu *mmu;
	struct nvkm_memory *memory;
	union {
		void *map;
		struct nvkm_vma *bar;
	};
	u8 type;
	bool io;
	bool mappable;
};

#define nvkm_umem(obj) container_of((obj), struct nvkm_umem, object)

int nvkm_umem_new(const struct nvkm_oclass *oclass, void *argv, u32 argc, struct
    nvkm_object **pobject);

#endif
