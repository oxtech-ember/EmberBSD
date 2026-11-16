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
 *   intel_gmch_*               the GMCH and AGP aperture of the chipsets before Sandy Bridge (the driver calls them for graphics
 *                              versions below 6): none here, every call refuses (an error where it has one, zeros for what it would
 *                              have filled in) and says so once.  The port of 5.6 had them over agp_i810; the older chipsets are
 *                              set up later.
 *   drm618_opregion_asls       where the opregion of the BIOS is (the register ASLS of the device in the PCI configuration space),
 *                              for the patched display/intel_opregion.c; a check can put an image in memory in its place.
 *   intel_gt_setup_lmem        the local memory of discrete cards: a GT without it answers -ENODEV, which the driver reads as "no local
 *                              memory" and goes on; one that claims it (HAS_LMEM) cannot be set up: -EOPNOTSUPP, said once, so the probe
 *                              fails where it is visible.
 */

#include <sys/cdefs.h>
#include <sys/param.h>

#include <linux/err.h>
#include <linux/ioport.h>

#include <drm/intel/i915_drm.h>
#include <drm/intel/intel-gtt.h>

#include "i915_drv.h"
#include "gt/intel_gt_types.h"
#include "gt/intel_region_lmem.h"
#include "display/intel_display_core.h"
#include "intel_pci_config.h"

#include <drm618_i915.h>
#include <drm618_refused.h>

struct resource intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);

/* ---- the GMCH of the older chipsets ------------------------------------------------------ */

int
intel_gmch_probe(struct pci_dev *bridge __unused, struct pci_dev *gpu __unused,
    struct agp_bridge_data *bridge_data __unused)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
	return 0;
}

void
intel_gmch_remove(void)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
}

bool
intel_gmch_enable_gtt(void)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
	return false;
}

void
intel_gmch_gtt_get(u64 *gtt_total, phys_addr_t *mappable_base, resource_size_t *mappable_end)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
	*gtt_total = 0;
	*mappable_base = 0;
	*mappable_end = 0;
}

void
intel_gmch_gtt_flush(void)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
}

void
intel_gmch_gtt_insert_page(dma_addr_t addr __unused, unsigned int pg __unused, unsigned int flags __unused)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
}

void
intel_gmch_gtt_insert_sg_entries(struct sg_table *st __unused, unsigned int pg_start __unused,
    unsigned int flags __unused)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
}

void
intel_gmch_gtt_clear_range(unsigned int first_entry __unused, unsigned int num_entries __unused)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
}

unsigned long
intel_gmch_gtt_read_entry(unsigned int pg __unused, bool *is_present, bool *is_local)
{

	DRM618_REFUSE("no GMCH or AGP aperture for the chipsets before Sandy Bridge");
	*is_present = false;
	*is_local = false;
	return 0;
}

/* ---- local memory -------------------------------------------------------------------------- */

struct intel_memory_region *
intel_gt_setup_lmem(struct intel_gt *gt)
{

	if (!HAS_LMEM(gt->i915))
		return ERR_PTR(-ENODEV);
	DRM618_REFUSE("local memory of a discrete card is not set up");
	return ERR_PTR(-EOPNOTSUPP);
}

/* ---- the opregion of the BIOS ------------------------------------------------------------- */

#ifdef DRM618_TESTSEAM
u32 (*drm618_opregion_asls_hook)(struct intel_display *);	/* only in the build of the checks */
#endif

u32
drm618_opregion_asls(struct intel_display *display)
{
	struct pci_dev *pdev;
	u32 asls = 0;

#ifdef DRM618_TESTSEAM
	if (drm618_opregion_asls_hook != NULL)
		return (*drm618_opregion_asls_hook)(display);
#endif
	pdev = to_pci_dev(display->drm->dev);
	if (pdev == NULL) {
		DRM618_REFUSE("the device has no PCI configuration space to read the opregion address from");
		return 0;
	}
	pci_read_config_dword(pdev, ASLS, &asls);
	return asls;
}
