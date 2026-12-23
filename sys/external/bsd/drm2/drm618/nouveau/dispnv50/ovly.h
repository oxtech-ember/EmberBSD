/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_OVLY_H_
#define _EMBERBSD_DISPNV50_OVLY_H_

/* The overlay channels (before GV100).  They reuse base channel methods. */
#include "base.h"

int nv50_ovly_new(struct nouveau_drm *, int head, struct nv50_wndw **);

int ovly507e_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
int ovly507e_new_(const struct nv50_wndw_func *, const u32 *format,
    struct nouveau_drm *, int head, s32 oclass, u32 interlock_data,
    struct nv50_wndw **);
int ovly507e_acquire(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
void ovly507e_release(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
int ovly507e_scale_set(struct nv50_wndw *, struct nv50_wndw_atom *);

int ovly827e_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
void ovly827e_ntfy_reset(struct nouveau_bo *, u32 offset);
int ovly827e_ntfy_wait_begun(struct nouveau_bo *, u32 offset,
    struct nvif_device *);
extern const u32 ovly827e_format[];

int ovly907e_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
extern const struct nv50_wndw_func ovly907e;

int ovly917e_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);

#endif
