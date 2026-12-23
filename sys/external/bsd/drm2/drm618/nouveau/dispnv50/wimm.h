/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_WIMM_H_
#define _EMBERBSD_DISPNV50_WIMM_H_

/* The window immediate channels (GV100 and later). */
#include "disp.h"

struct nv50_wndw;

int nv50_wimm_init(struct nouveau_drm *, struct nv50_wndw *);
int wimmc37b_init(struct nouveau_drm *, s32 oclass, struct nv50_wndw *);

#endif
