/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/include/drm/intel/i915_drm.h (the registers), dist618/drm/i915
 * (gem/i915_gem_stolen.c, gt/intel_ggtt.c, i915_pci.c, display/intel_opregion.c, display/intel_plane_initial.c), the
 * layout of the DMAR table in the specification of Intel VT-d; the GPL original was not read.
 *
 * What is looked at before the probe of the i915 driver gets a device, and the stolen memory that the driver is told
 * of.  The facts are read once (drm618_i915_facts_read: the configuration space, the ACPI table DMAR, the signature of
 * the opregion, two status registers of the IOMMU), and judged by functions that read nothing (drm618_i915_facts_check,
 * drm618_i915_stolen, drm618_i915_dmar_unit), so that the checks run them on the numbers of real machines.
 */
#ifndef _DRM618_I915_CHECKS_H_
#define _DRM618_I915_CHECKS_H_

#include <sys/types.h>

struct drm618_i915;

struct drm618_i915_facts {
	unsigned	f_ver;		/* graphics version: 100 * version + release (1200, 1270) */
	bool		f_dgfx;		/* a discrete card */
	uint32_t	f_command;	/* the PCI command and status register */
	int		f_dstate;	/* the power state (0: D0), -1: no power capability */
	uint64_t	f_mmio, f_mmio_size;		/* BAR 0: the registers and the GTT */
	uint64_t	f_aperture, f_aperture_size;	/* BAR 2 */
	uint16_t	f_ggc;		/* the graphics control register (the sizes of the GTT and of the stolen memory) */
	uint64_t	f_bsm;		/* the base of the stolen memory, as the register has it */
	uint32_t	f_asls;		/* the address of the opregion */
	bool		f_opregion;	/* the signature of an opregion is there */
	int		f_iommu;	/* 1: the IOMMU translates the DMA of the device or keeps it from memory, 0: neither, -1: not known */
	/* does the range [start, end) hold memory that the kernel uses as RAM */
	bool		(*f_is_ram)(uint64_t start, uint64_t end);
};

/* The stolen memory of the facts: size 0 for none. */
struct drm618_i915_stolen {
	uint64_t	s_start, s_size;
};

/*
 * Graphics version 11 to 12.10, integrated: what the registers GGC and BSM say.  Nothing (size 0) for the others: from
 * version 12.70 the driver reads its stolen memory by itself, the older ones are not set up.  0, or the reason (a text)
 * why the registers cannot be believed.
 */
const char	*drm618_i915_stolen(const struct drm618_i915_facts *, struct drm618_i915_stolen *);

/*
 * All the reasons why the device must not be probed, each said with say (one line); the number of them.  0: the
 * device may be probed, and the stolen memory is in the last argument.
 */
unsigned	drm618_i915_facts_check(const struct drm618_i915_facts *, void (*say)(const char *, ...) __printflike(1, 2),
		    struct drm618_i915_stolen *);

/*
 * The register base of the remapping unit of the PCI device (segment, bus 0, dev, fn) in a DMAR table of len bytes (the
 * one that names the device, else the one that has the rest of the segment); false: none, or the table is not whole.
 */
bool		drm618_i915_dmar_unit(const void *table, size_t len, unsigned segment, unsigned dev, unsigned fn,
		    uint64_t *base);

/* the facts of the device of the glue (after pdev_init); false: not on this architecture */
bool		drm618_i915_facts_read(struct drm618_i915 *, struct drm618_i915_facts *);

/*
 * The whole: read, judge, set intel_graphics_stolen_res.  0, or -ENODEV (said).  A device whose driver record has no
 * description (not the i915 driver's) is let through.
 */
int		drm618_i915_checks(struct drm618_i915 *);

#endif	/* _DRM618_I915_CHECKS_H_ */
