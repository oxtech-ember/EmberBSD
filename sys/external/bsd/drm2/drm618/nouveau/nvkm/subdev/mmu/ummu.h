/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_UMMU_HOST_H_
#define _EMBERBSD_NVKM_UMMU_HOST_H_
#include <core/object.h>
#include <subdev/mmu/priv.h>

struct nvkm_ummu {
	struct nvkm_object object;
	struct nvkm_mmu *mmu;
};

/* No custom destructor: nvkm_object_del frees the object pointer itself. */
_Static_assert(offsetof(struct nvkm_ummu, object) == 0,
    "nvkm_ummu must begin with nvkm_object");

#define nvkm_ummu(obj) container_of((obj), struct nvkm_ummu, object)

int nvkm_ummu_new(struct nvkm_device *device, const struct nvkm_oclass *oclass,
    void *argv, u32 argc, struct nvkm_object **pobject);

#endif
