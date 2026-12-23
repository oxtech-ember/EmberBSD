/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_WNDW_H_
#define _EMBERBSD_DISPNV50_WNDW_H_

#include <drm/drm_fourcc.h>
#include <drm/drm_plane.h>

#include "atom.h"
#include "core.h"
#include "disp.h"
#include "head.h"
#include "lut.h"

struct nv50_wndw;

/* A context DMA of a window channel, one per page kind. */
struct nv50_wndw_ctxdma {
	struct list_head head;
	struct nvif_object object;
};

/* Methods of a plane, per channel class. */
struct nv50_wndw_func {
	int (*acquire)(struct nv50_wndw *, struct nv50_wndw_atom *,
	    struct nv50_head_atom *);
	void (*release)(struct nv50_wndw *, struct nv50_wndw_atom *,
	    struct nv50_head_atom *);
	void (*prepare)(struct nv50_wndw *, struct nv50_head_atom *,
	    struct nv50_wndw_atom *);

	int (*sema_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*sema_clr)(struct nv50_wndw *);
	void (*ntfy_reset)(struct nouveau_bo *, u32 offset);
	int (*ntfy_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*ntfy_clr)(struct nv50_wndw *);
	int (*ntfy_wait_begun)(struct nouveau_bo *, u32 offset,
	    struct nvif_device *);

	void (*ilut)(struct nv50_wndw *, struct nv50_wndw_atom *, int size);
	bool ilut_identity;
	int ilut_size;
	bool olut_core;

	void (*csc)(struct nv50_wndw *, struct nv50_wndw_atom *,
	    const struct drm_color_ctm *);
	int (*csc_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*csc_clr)(struct nv50_wndw *);
	int (*xlut_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*xlut_clr)(struct nv50_wndw *);
	int (*image_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*image_clr)(struct nv50_wndw *);
	int (*scale_set)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*blend_set)(struct nv50_wndw *, struct nv50_wndw_atom *);

	int (*update)(struct nv50_wndw *, u32 *interlock);
};

/* Position methods of the immediate (PIO or push) channel of a plane. */
struct nv50_wimm_func {
	int (*point)(struct nv50_wndw *, struct nv50_wndw_atom *);
	int (*update)(struct nv50_wndw *, u32 *interlock);
};

/* A plane and its channels. */
struct nv50_wndw {
	const struct nv50_wndw_func *func;
	const struct nv50_wimm_func *immd;
	int id;

	struct {
		enum nv50_disp_interlock_type type;
		u32 data;		/* Bits of this channel. */
		u32 wimm;		/* Bits of the immediate channel. */
	} interlock;

	struct drm_plane plane;

	struct nv50_lut ilut;

	struct nv50_dmac wndw;
	struct nv50_dmac wimm;

	/* Offsets in nv50_disp.sync. */
	u16 ntfy;
	u16 sema;
	u32 data;

	struct {
		struct nvif_object *parent;
		struct list_head list;
	} ctxdma;
};

#define nv50_wndw(p) container_of((p), struct nv50_wndw, plane)

/* The plane functions of wndw.c; the name is also that of the macro. */
extern const struct drm_plane_funcs nv50_wndw;

int nv50_wndw_new(struct nouveau_drm *, enum drm_plane_type, int index,
    struct nv50_wndw **);
int nv50_wndw_new_(const struct nv50_wndw_func *, struct drm_device *,
    enum drm_plane_type, const char *name, int index, const u32 *format,
    u32 heads, enum nv50_disp_interlock_type, u32 interlock_data,
    struct nv50_wndw **);
void nv50_wndw_flush_set(struct nv50_wndw *, u32 *interlock,
    struct nv50_wndw_atom *);
void nv50_wndw_flush_clr(struct nv50_wndw *, u32 *interlock, bool flush,
    struct nv50_wndw_atom *);
void nv50_wndw_ntfy_enable(struct nv50_wndw *, struct nv50_wndw_atom *);
int nv50_wndw_wait_armed(struct nv50_wndw *, struct nv50_wndw_atom *);

/* Functions of the base channel that the window channels reuse. */
int base507c_ntfy_wait_begun(struct nouveau_bo *, u32 offset,
    struct nvif_device *);
void base907c_csc(struct nv50_wndw *, struct nv50_wndw_atom *,
    const struct drm_color_ctm *);

int wndwc37e_new(struct nouveau_drm *, enum drm_plane_type, int index,
    s32 oclass, struct nv50_wndw **);
int wndwc37e_new_(const struct nv50_wndw_func *, struct nouveau_drm *,
    enum drm_plane_type, int index, s32 oclass, u32 heads,
    struct nv50_wndw **);
int wndwc37e_acquire(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
void wndwc37e_release(struct nv50_wndw *, struct nv50_wndw_atom *,
    struct nv50_head_atom *);
int wndwc37e_sema_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int wndwc37e_sema_clr(struct nv50_wndw *);
int wndwc37e_ntfy_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int wndwc37e_ntfy_clr(struct nv50_wndw *);
int wndwc37e_image_clr(struct nv50_wndw *);
int wndwc37e_blend_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int wndwc37e_update(struct nv50_wndw *, u32 *interlock);

int wndwc57e_new(struct nouveau_drm *, enum drm_plane_type, int index,
    s32 oclass, struct nv50_wndw **);
void wndwc57e_ilut(struct nv50_wndw *, struct nv50_wndw_atom *, int size);
int wndwc57e_ilut_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int wndwc57e_ilut_clr(struct nv50_wndw *);
int wndwc57e_csc_set(struct nv50_wndw *, struct nv50_wndw_atom *);
int wndwc57e_csc_clr(struct nv50_wndw *);
extern const u64 wndwc57e_modifiers[];

int wndwc67e_new(struct nouveau_drm *, enum drm_plane_type, int index,
    s32 oclass, struct nv50_wndw **);

int wndwca7e_new(struct nouveau_drm *, enum drm_plane_type, int index,
    s32 oclass, struct nv50_wndw **);
extern const u64 wndwca7e_modifiers[];

#endif
