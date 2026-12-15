/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DRM618_TTM_DMA_H_
#define _DRM618_TTM_DMA_H_

#include <sys/types.h>

struct device;
struct ttm_pool;
struct ttm_tt;

/* Allocate pages only if the device can map them through bus_dma. */
int	drm618_ttm_dma_alloc(struct ttm_pool *, struct ttm_tt *);

/* Synchronize a populated, pool-owned TT. The caller holds the BO stable. */
bool	drm618_ttm_sync(const struct device *, const struct ttm_tt *, bool);

#endif
