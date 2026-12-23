/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD. */

#ifndef _DRM618_NOUVEAU_SHM_H_
#define _DRM618_NOUVEAU_SHM_H_

#include <linux/types.h>

struct device;

/*
 * Zeroed coherent memory of a device whose pages need not be contiguous.
 * size is a multiple of the page size; pages gets the bus address of every
 * page.  Returns a contiguous kernel mapping, or NULL.
 */
void	*drm618_nouveau_shm_alloc(struct device *, size_t, dma_addr_t *);
void	drm618_nouveau_shm_free(void *);

/* module load and unload */
void	drm618_nouveau_shm_init(void);
void	drm618_nouveau_shm_fini(void);

#endif	/* _DRM618_NOUVEAU_SHM_H_ */
