/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_BASE_H_
#define _EMBERBSD_DISPNV50_BASE_H_

/*
 * The base channels (primary planes before GV100).  wndw.h declares the two
 * functions that the window channels also use.
 */
#include "wndw.h"

int nv50_base_new(struct nouveau_drm *, int head, struct nv50_wndw **);

int base507c_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
int base507c_new_(const struct nv50_wndw_func *, const u32 *format,
    struct nouveau_drm *, int head, s32 oclass, u32 interlock_data,
    struct nv50_wndw **);
extern const u32 base507c_format[];
int base507c_acquire(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
void base507c_release(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
int base507c_sema_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int base507c_sema_clr(struct nv50_wndw *);
void base507c_ntfy_reset(struct nouveau_bo *, u32 offset);
int base507c_ntfy_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int base507c_ntfy_clr(struct nv50_wndw *);
int base507c_xlut_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int base507c_xlut_clr(struct nv50_wndw *);
int base507c_image_clr(struct nv50_wndw *);
int base507c_update(struct nv50_wndw *, u32 *interlock);

int base827c_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);

int base907c_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);
extern const struct nv50_wndw_func base907c;

int base917c_new(struct nouveau_drm *, int head, s32 oclass,
    struct nv50_wndw **);

#endif
