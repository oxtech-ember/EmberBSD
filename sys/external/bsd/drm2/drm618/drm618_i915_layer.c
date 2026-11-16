/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the names in dist618/drm/i915 (gem/i915_gem_stolen.c, gt/intel_ggtt.c,
 * gt/intel_gt.c, gt/intel_region_lmem.h) and the headers dist618/include/drm/intel/i915_drm.h and the layer's
 * drm/intel/intel-gtt.h; the GPL original was not read.
 *
 * What the i915 driver of 6.18 needs from the system that is not a general Linux interface: definitions of
 * its own, which are compiled into the module i915drm618 and into the test module drmkms618_test, so that the
 * code that the checks run is the code that is linked into the driver.  Without the i915 headers
 * on the include path of the 6.18 core, so not in drmkms618 (see sys/modules/drmkms618_test/Makefile for the flags).
 *
 *   intel_graphics_stolen_res  the stolen memory that the early quirks of Linux find in the chipset registers: empty.
 *                              The platforms that are supported (Meteor Lake, Arrow Lake) take their stolen
 *                              memory from the BARs and registers of the device (gem/i915_gem_stolen.c); the
 *                              older ones, whose code reads this resource, are not set up yet.
 */

#include <sys/cdefs.h>
#include <sys/param.h>

#include <linux/ioport.h>

#include <drm/intel/i915_drm.h>

struct resource intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);
