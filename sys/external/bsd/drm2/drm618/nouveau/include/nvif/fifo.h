/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_FIFO_HOST_H_
#define _EMBERBSD_NVIF_FIFO_HOST_H_
#include <nvif/device.h>

u64 nvif_fifo_runlist(struct nvif_device *, u64);

/* Prefer dedicated copy engines to the runlists shared with graphics. */
static inline u64
nvif_fifo_runlist_ce(struct nvif_device *dev)
{
	u64 graphics = nvif_fifo_runlist(dev, NV_DEVICE_HOST_RUNLIST_ENGINES_GR);
	u64 copy = nvif_fifo_runlist(dev, NV_DEVICE_HOST_RUNLIST_ENGINES_CE);
	u64 copy_only = copy & ~graphics;

	if (copy == 0 || copy_only != 0)
		return copy_only;
	return graphics;
}
#endif
