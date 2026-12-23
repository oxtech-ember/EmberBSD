/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_DISPNV50_LUT_H_
#define _EMBERBSD_DISPNV50_LUT_H_

#include <nvif/mem.h>

struct drm_color_lut;
struct drm_property_blob;
struct nv50_disp;

/* A LUT in video memory with two buffers, used in turn. */
struct nv50_lut {
	struct nvif_mem mem[2];
};

int nv50_lut_init(struct nv50_disp *, struct nvif_mmu *, struct nv50_lut *);
void nv50_lut_fini(struct nv50_lut *);
/* Fill one buffer and return its address in video memory. */
u32 nv50_lut_load(struct nv50_lut *, int buffer, struct drm_property_blob *,
    void (*load)(struct drm_color_lut *, int, void __iomem *));

#endif
