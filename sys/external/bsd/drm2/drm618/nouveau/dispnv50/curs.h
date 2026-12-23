/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_CURS_H_
#define _EMBERBSD_DISPNV50_CURS_H_

/* The cursor channels.  They are PIO channels without a push buffer. */
#include <linux/errno.h>

#include "wndw.h"

int nv50_curs_new(struct nouveau_drm *, int head, struct nv50_wndw **);

extern const struct nv50_wimm_func curs507a;
bool curs507a_space(struct nv50_wndw *);
int curs507a_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
int curs507a_new_(const struct nv50_wimm_func *, struct nouveau_drm *,
    int head, s32 oclass, u32 interlock_data, struct nv50_wndw **);

int curs907a_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);

int cursc37a_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);

/*
 * Wait until the PIO channel of a cursor takes size more methods.  chan is
 * the wimm member of a cursor window.  curs507a_space() waits for four free
 * entries; a caller writes one.
 */
static inline int
nvif_chan_wait(struct nv50_dmac *chan, u32 size)
{
	struct nv50_wndw *wndw = container_of(chan, struct nv50_wndw, wimm);

	if (WARN_ON(size > 4))
		return -EINVAL;
	return curs507a_space(wndw) ? 0 : -ETIMEDOUT;
}

#endif
