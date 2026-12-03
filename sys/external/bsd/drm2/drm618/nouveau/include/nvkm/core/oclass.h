/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef EMBER_NVKM_OBJECT_CLASS_H
#define EMBER_NVKM_OBJECT_CLASS_H

#include <core/os.h>
#include <core/debug.h>

struct nvkm_client;
struct nvkm_engine;
struct nvkm_object;
struct nvkm_object_func;
struct nvkm_oclass;

/* The class tables and constructors use this contract inside nouveau618. */
typedef int nvkm_class_ctor(const struct nvkm_oclass *, void *, u32,
    struct nvkm_object **);

struct nvkm_sclass {
	s16 minver;
	s16 maxver;
	s32 oclass;
	const struct nvkm_object_func *func;
	nvkm_class_ctor *ctor;
};

/* The NVIF ioctl code marshals the externally visible fields separately. */
struct nvkm_oclass {
	struct nvkm_client *client;
	struct nvkm_object *parent;
	struct nvkm_engine *engine;
	struct nvkm_sclass base;
	u64 object;
	u32 handle;
	const void *engn;
	const void *priv;
	nvkm_class_ctor *ctor;
};

#endif
