/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_CORE_H_
#define _EMBERBSD_DISPNV50_CORE_H_

#include "atom.h"
#include "disp.h"

struct nv50_core;
struct nv50_head_func;
#if IS_ENABLED(CONFIG_DEBUG_FS)
struct nv50_crc_func;
#endif

/* Output resource methods of the core channel: DAC, SOR or PIOR. */
struct nv50_outp_func {
	int (*ctrl)(struct nv50_core *, int or, u32 ctrl,
	    struct nv50_head_atom *);
	void (*get_caps)(struct nv50_disp *, struct nouveau_encoder *, int or);
};

struct nv50_core_func {
	int (*init)(struct nv50_core *);
	void (*ntfy_init)(struct nouveau_bo *, u32 offset);
	int (*caps_init)(struct nouveau_drm *, struct nv50_disp *);
	s32 caps_class;
	int (*ntfy_wait_done)(struct nouveau_bo *, u32 offset,
	    struct nvif_device *);
	int (*update)(struct nv50_core *, u32 *interlock, bool ntfy);

	struct {
		int (*owner)(struct nv50_core *);
	} wndw;

	const struct nv50_head_func *head;
#if IS_ENABLED(CONFIG_DEBUG_FS)
	const struct nv50_crc_func *crc;
#endif
	const struct nv50_outp_func *dac;
	const struct nv50_outp_func *sor;
	const struct nv50_outp_func *pior;
};

/* The core channel. */
struct nv50_core {
	const struct nv50_core_func *func;
	struct nv50_disp *disp;

	struct nv50_dmac chan;

	bool assign_windows;
};

int nv50_core_new(struct nouveau_drm *, struct nv50_core **);
void nv50_core_del(struct nv50_core **);

int core507d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);
int core507d_new_(const struct nv50_core_func *, struct nouveau_drm *,
    s32 oclass, struct nv50_core **);
int core507d_init(struct nv50_core *);
void core507d_ntfy_init(struct nouveau_bo *, u32 offset);
int core507d_read_caps(struct nv50_disp *);
int core507d_caps_init(struct nouveau_drm *, struct nv50_disp *);
int core507d_ntfy_wait_done(struct nouveau_bo *, u32 offset,
    struct nvif_device *);
int core507d_update(struct nv50_core *, u32 *interlock, bool ntfy);

extern const struct nv50_outp_func dac507d;
extern const struct nv50_outp_func sor507d;
extern const struct nv50_outp_func pior507d;

int core827d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);

int core907d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);
int core907d_caps_init(struct nouveau_drm *, struct nv50_disp *);
extern const struct nv50_outp_func dac907d;
extern const struct nv50_outp_func sor907d;

int core917d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);

int corec37d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);
int corec37d_caps_init(struct nouveau_drm *, struct nv50_disp *);
void corec37d_ntfy_init(struct nouveau_bo *, u32 offset);
int corec37d_ntfy_wait_done(struct nouveau_bo *, u32 offset,
    struct nvif_device *);
int corec37d_update(struct nv50_core *, u32 *interlock, bool ntfy);
int corec37d_wndw_owner(struct nv50_core *);
extern const struct nv50_outp_func sorc37d;

int corec57d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);

int coreca7d_new(struct nouveau_drm *, s32 oclass, struct nv50_core **);

#endif
