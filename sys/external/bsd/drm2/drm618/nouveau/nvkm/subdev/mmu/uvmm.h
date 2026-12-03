/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_UVMM_HOST_H_
#define _EMBERBSD_NVKM_UVMM_HOST_H_
#include <core/object.h>
#include <subdev/mmu/vmm.h>

struct nvkm_uvmm {
	struct nvkm_vmm *vmm;
	struct nvkm_object object;
};

#define nvkm_uvmm(obj) container_of((obj), struct nvkm_uvmm, object)

int nvkm_uvmm_new(const struct nvkm_oclass *oclass, void *argv, u32 argc, struct
    nvkm_object **pobject);

#endif
