/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_DISP_HOST_H_
#define _EMBERBSD_NVIF_DISP_HOST_H_
#include <nvif/object.h>
struct nvif_device;

struct nvif_disp {
	struct nvif_object object;
	unsigned long head_mask;
	unsigned long conn_mask;
	unsigned long outp_mask;
};

int nvif_disp_ctor(struct nvif_device *, const char *, s32, struct nvif_disp *);
void nvif_disp_dtor(struct nvif_disp *);
#endif
