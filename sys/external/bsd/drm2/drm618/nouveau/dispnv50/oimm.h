/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_OIMM_H_
#define _EMBERBSD_DISPNV50_OIMM_H_

/* The overlay immediate channels (before GV100). */
#include "curs.h"

int nv50_oimm_init(struct nouveau_drm *, struct nv50_wndw *);
int oimm507b_init(struct nouveau_drm *, s32 oclass, struct nv50_wndw *);

#endif
