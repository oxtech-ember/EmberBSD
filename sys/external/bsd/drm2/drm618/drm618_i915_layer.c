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
 *   intel_graphics_stolen_res  the stolen memory that the early quirks of Linux find in the chipset registers: empty until
 *                              drm618_i915_checks.c has read it from the device (graphics version 11 to 12.10).  Meteor
 *                              Lake and Arrow Lake take theirs from the BARs and registers of the device
 *                              (gem/i915_gem_stolen.c); the older ones are not set up.
 *   intel_gmch_*               the GMCH and AGP aperture of the chipsets before Sandy Bridge (the driver calls them for graphics
 *                              versions below 6): none here, every call refuses (an error where it has one, zeros for what it would
 *                              have filled in) and says so once.  The port of 5.6 had them over agp_i810; the older chipsets are
 *                              set up later.
 *   PXP, GSC, HDCP through the GSC   not available (no MEI bus, no auxiliary devices): the answers are those the callers read as "none"
 *                              (-ENODEV: intel_pxp_init, intel_hdcp_gsc_init), predicates false, void calls say it once; where the real
 *                              function does nothing on a device without the feature (GSC, LPE audio, DSI) so does this one, silently, because
 *                              that is the normal answer (intel_lpe_audio_notify and vlv_dsi_min_cdclk are called for every audio enable and
 *                              every modeset)
 *   LPE audio, DSI of the VBT, Valleyview DSI, debugfs of a GT   not here (platforms and interfaces that this system does not have)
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
#include "display/intel_lpe_audio.h"
#include "display/intel_hdcp_gsc_message.h"
#include "display/intel_dsi_vbt.h"
#include "display/intel_dsi.h"
#include "display/vlv_dsi.h"
#include "gt/intel_gsc.h"
#include "gt/intel_gt_debugfs.h"
#include "pxp/intel_pxp.h"
#include "pxp/intel_pxp_huc.h"
#include <linux/mei_aux.h>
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

/* ---- PXP: no protected content (no MEI bus, no TEE) ------------------------------------------------ */

bool
intel_pxp_is_enabled(const struct intel_pxp *pxp __unused)
{

	return false;
}

bool
intel_pxp_is_active(const struct intel_pxp *pxp __unused)
{

	return false;
}

int
intel_pxp_init(struct drm_i915_private *i915 __unused)
{

	DRM618_REFUSE("no protected content (PXP): there is no MEI bus here");
	return -ENODEV;		/* i915_driver_hw_probe: -ENODEV is "no PXP" and the probe goes on */
}

void
intel_pxp_fini(struct drm_i915_private *i915 __unused)
{

	/* intel_pxp_init made nothing: nothing to undo */
}

int
intel_pxp_start(struct intel_pxp *pxp __unused)
{

	DRM618_REFUSE("no protected content (PXP)");
	return -ENODEV;
}

int
intel_pxp_key_check(struct drm_gem_object *obj __unused, bool assign __unused)
{

	DRM618_REFUSE("no protected content (PXP)");
	return -ENODEV;
}

int
intel_pxp_get_readiness_status(struct intel_pxp *pxp __unused, int timeout_ms __unused)
{

	DRM618_REFUSE("no protected content (PXP)");
	return -ENODEV;
}

int
intel_pxp_huc_load_and_auth(struct intel_pxp *pxp __unused)
{

	DRM618_REFUSE("no HuC authentication through the GSC (PXP)");
	return -ENODEV;
}

/* ---- the GSC and its MEI devices ---------------------------------------------------------------------- */

void
intel_gsc_init(struct intel_gsc *gsc __unused, struct drm_i915_private *i915)
{

	/* as the real one: a device without a GSC has nothing to make */
	if (!HAS_HECI_GSC(i915))
		return;
	DRM618_REFUSE("the MEI devices of the GSC are not made: there is no auxiliary bus here");
}

void
intel_gsc_fini(struct intel_gsc *gsc __unused)
{

	/* intel_gsc_init made nothing: nothing to remove */
}

void
intel_gsc_irq_handler(struct intel_gt *gt, u32 iir __unused)
{

	if (!HAS_HECI_GSC(gt->i915))
		return;
	DRM618_REFUSE("an interrupt of the GSC, which has no MEI device here");
}

int
intel_hdcp_gsc_init(struct intel_display *display __unused)
{

	DRM618_REFUSE("no HDCP through the GSC: there is no MEI bus here");
	return -ENODEV;		/* intel_hdcp_component_init: a debug line, HDCP 2 is not offered */
}

void
intel_hdcp_gsc_fini(struct intel_display *display __unused)
{

	/* intel_hdcp_gsc_init made nothing: nothing to undo */
}

struct device *
drm618_aux_device_of(struct mei_aux_device *adev __unused)
{

	DRM618_REFUSE("there is no auxiliary bus: no device of an auxiliary device");
	return NULL;
}

/* ---- LPE audio of Valleyview and Cherryview ------------------------------------------------------------ */

int
intel_lpe_audio_init(struct intel_display *display)
{

	/* every platform but those two answers -ENODEV, and intel_audio_init goes to the component: that is normal */
	if (!display->platform.valleyview && !display->platform.cherryview)
		return -ENODEV;
	DRM618_REFUSE("the LPE audio of this platform is not made");
	return -ENODEV;
}

void
intel_lpe_audio_irq_handler(struct intel_display *display __unused)
{

	DRM618_REFUSE("an interrupt of the LPE audio, which is not made here");
}

void
intel_lpe_audio_notify(struct intel_display *display, enum transcoder cpu_transcoder __unused,
    enum port port __unused, const void *eld __unused, int ls_clock __unused, bool dp_output __unused)
{

	/* called for every audio enable and disable: nothing to tell when there is no LPE audio device */
	if (display->audio.lpe.platdev == NULL)
		return;
	DRM618_REFUSE("the LPE audio device is not made here: nothing is told to it");
}

void
intel_lpe_audio_teardown(struct intel_display *display __unused)
{

	DRM618_REFUSE("the LPE audio device is not made here: none to remove");
}

/* ---- DSI panels --------------------------------------------------------------------------------------- */

int
vlv_dsi_min_cdclk(const struct intel_crtc_state *crtc_state)
{

	/* asked of every crtc at every modeset: no DSI output, no minimum */
	if (!intel_crtc_has_type(crtc_state, INTEL_OUTPUT_DSI))
		return 0;
	DRM618_REFUSE("no DSI of Valleyview: no minimum cdclk for it");
	return 0;
}

void
vlv_dsi_init(struct intel_display *display __unused)
{

	DRM618_REFUSE("no DSI of Valleyview, Cherryview or Broxton");
}

bool
intel_dsi_vbt_init(struct intel_dsi *intel_dsi __unused, u16 panel_id __unused)
{

	DRM618_REFUSE("no DSI panel sequences of the VBT");
	return false;
}

void
intel_dsi_vbt_exec_sequence(struct intel_dsi *intel_dsi __unused, enum mipi_seq seq_id __unused)
{

	DRM618_REFUSE("no DSI panel sequences of the VBT");
}

void
intel_dsi_log_params(struct intel_dsi *intel_dsi __unused)
{

	DRM618_REFUSE("no DSI panel parameters of the VBT");
}

/* ---- debugfs ---------------------------------------------------------------------------------------- */

void
intel_gt_debugfs_register(struct intel_gt *gt __unused)
{

	DRM618_NOTE("no debugfs: the files of the GT are not made");
}
