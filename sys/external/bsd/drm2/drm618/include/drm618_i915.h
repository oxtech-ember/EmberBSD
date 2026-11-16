/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the names in dist618/drm/i915 (display/intel_opregion.c); the GPL
 * original was not read.
 *
 * What the i915 driver of the layer (drm618_i915_layer.c) offers to the patched files of dist618 and to the checks.
 */
#ifndef _DRM618_I915_H_
#define _DRM618_I915_H_

#include <linux/types.h>

struct intel_display;

/*
 * The address of the opregion of the BIOS: the register ASLS of the device in the PCI configuration space, 0 for none.
 * A check puts its own function in drm618_opregion_asls_hook to hand over the address of an image in memory.
 */
extern u32 (*drm618_opregion_asls_hook)(struct intel_display *);
u32	drm618_opregion_asls(struct intel_display *);

#endif	/* _DRM618_I915_H_ */
