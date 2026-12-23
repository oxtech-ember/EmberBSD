/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_DISP_H_
#define _EMBERBSD_DISPNV50_DISP_H_

#include <linux/mutex.h>

#include <nvif/object.h>
#include <nvif/push.h>

#include "nouveau_drv.h"
#include "nouveau_display.h"
#include "nouveau_encoder.h"

struct nv50_core;
struct nouveau_bo;

/* Display state of a device; nouveau_display(dev)->priv. */
struct nv50_disp {
	struct nvif_disp *disp;
	struct nv50_core *core;

	struct nvif_object caps;	/* GV100 and later. */
	struct nouveau_bo *sync;	/* Notifiers and semaphores, one page. */

	struct mutex mutex;
};

static inline struct nv50_disp *
nv50_disp(struct drm_device *dev)
{
	return nouveau_display(dev)->priv;
}

/*
 * Offsets in the page of nv50_disp.sync.  The core notifier is first:
 * sor907d_get_caps() reads it from the start of the page.  A channel has
 * 0x40 bytes: its semaphore, then at +0x20 two notifiers of 0x10 bytes
 * that it uses in turn.  The offsets follow the behaviour of a reference
 * build.
 */
#define NV50_DISP_CORE_NTFY		0x000
#define NV50_DISP_WNDW_SEM0(id)		(0x040 + (id) * 0x40)
#define NV50_DISP_WNDW_NTFY(id)		(0x060 + (id) * 0x40)
#define NV50_DISP_BASE_SEM0(id)		(0x040 + (id) * 0x40)
#define NV50_DISP_BASE_NTFY(id)		(0x060 + (id) * 0x40)
#define NV50_DISP_OVLY_SEM0(id)		(0x140 + (id) * 0x40)
#define NV50_DISP_OVLY_NTFY(id)		(0x160 + (id) * 0x40)

/* Index of the interlock words that one commit collects. */
enum nv50_disp_interlock_type {
	NV50_DISP_INTERLOCK_CORE,
	NV50_DISP_INTERLOCK_CURS,
	NV50_DISP_INTERLOCK_BASE,
	NV50_DISP_INTERLOCK_OVLY,
	NV50_DISP_INTERLOCK_WNDW,
	NV50_DISP_INTERLOCK_WIMM,
	NV50_DISP_INTERLOCK__SIZE
};

/* A display channel: its user area. */
struct nv50_chan {
	struct nvif_object user;
	struct nvif_device *device;
};

/* A display channel with a push buffer. */
struct nv50_dmac {
	struct nv50_chan base;
	struct nvif_push push;

	struct nvif_object vram;	/* Context DMA of video memory. */
	struct nvif_object sync;	/* Context DMA of nv50_disp.sync. */

	/* Positions in the push buffer, in words. */
	u32 cur;
	u32 put;
	u32 max;
};

/* A negative syncbuf asks for a channel without context DMAs. */
int nv50_dmac_create(struct nouveau_drm *, const s32 *oclass, u8 head,
    void *data, u32 size, s64 syncbuf, struct nv50_dmac *);
void nv50_dmac_destroy(struct nv50_dmac *);

struct nouveau_encoder *nv50_real_outp(struct drm_encoder *);

/* Format modifiers of the displays before GV100. */
extern const u64 disp50xx_modifiers[];
extern const u64 disp90xx_modifiers[];

#endif
