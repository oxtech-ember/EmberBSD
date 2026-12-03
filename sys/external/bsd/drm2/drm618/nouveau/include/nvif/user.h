/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_USER_HOST_H_
#define _EMBERBSD_NVIF_USER_HOST_H_
#include <nvif/object.h>
struct nvif_device;
struct nvif_user;

struct nvif_user_func {
	u64 (*time)(struct nvif_user *);
	void (*doorbell)(struct nvif_user *, u32);
};

struct nvif_user {
	struct nvif_object object;
	const struct nvif_user_func *func;
};

extern const struct nvif_user_func nvif_userc361;

int nvif_user_ctor(struct nvif_device *device, const char *name);
void nvif_user_dtor(struct nvif_device *device);

#endif
