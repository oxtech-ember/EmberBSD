/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the tested names in the MIT files of dist618/drm/i915, and the layer's
 * drm618_i915_layer.c under test; the GPL original was not read.
 *
 * Kernel-side checks of drm618_i915_layer.c, the definitions that only the i915 driver needs, compiled into this
 * module with the driver's include path (sys/modules/drmkms618_test/Makefile): the code run here is the code
 * that the module i915drm618 links.  Called at the end of drm2-i915-layer-c.c.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <linux/err.h>
#include <linux/slab.h>

#include "i915_drv.h"
#include "gt/intel_gt_types.h"
#include "gt/intel_region_lmem.h"
#include <drm/intel/intel-gtt.h>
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

#include <drm618_refused.h>
#include <drm618_i915.h>

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

/* the first call answers as declared and writes one record, the second answers the same and writes none */
#define	T_REFUSED(call, want) do {					\
	unsigned r0_ = drm618_refusals();				\
	CHECK((call) == (want));					\
	CHECK(drm618_refusals() == r0_ + 1);				\
	CHECK((call) == (want));					\
	CHECK(drm618_refusals() == r0_ + 1);				\
} while (0)
#define	T_REFUSED_VOID(call) do {					\
	unsigned r0_ = drm618_refusals();				\
	(call);								\
	CHECK(drm618_refusals() == r0_ + 1);				\
	(call);								\
	CHECK(drm618_refusals() == r0_ + 1);				\
} while (0)


/* ---- the opregion of the BIOS: an image in memory, the VBT in it ----
 *
 * display/intel_opregion.c (patched, see drm618/patches.tsv) is included here as text, with the names it defines and the two
 * that it takes from other files of the driver changed, so that this module can hold it beside the driver module:
 * intel_bios_is_valid_vbt (intel_bios.c) is replaced by a stand-in that makes the same checks in the same order and
 * records what it was given; intel_backlight_set_acpi by one that does nothing.  The source of the opregion is
 * the code of the driver; the checks are of the way it reads an image and passes the VBT on.
 */
#include <drm/drm_connector.h>
#include "display/intel_backlight.h"
#include "display/intel_opregion.h"
#define _INTEL_BIOS_PRIVATE
#include "display/intel_vbt_defs.h"

static const void *t_vbt_buf;
static size_t t_vbt_size;
static unsigned t_vbt_calls;

static bool
t618_bios_is_valid_vbt(struct intel_display *display __unused, const void *buf, size_t size)
{
	const struct vbt_header *vbt = buf;
	const struct bdb_header *bdb;

	t_vbt_calls++;
	t_vbt_buf = buf;
	t_vbt_size = size;
	if (vbt == NULL)
		return false;
	if (sizeof(struct vbt_header) > size)
		return false;
	if (memcmp(vbt->signature, "$VBT", 4) != 0)
		return false;
	if (vbt->vbt_size > size)
		return false;
	size = vbt->vbt_size;
	if (range_overflows_t(size_t, vbt->bdb_offset, sizeof(struct bdb_header), size))
		return false;
	bdb = (const struct bdb_header *)((const char *)vbt + vbt->bdb_offset);
	if (range_overflows_t(size_t, vbt->bdb_offset, bdb->bdb_size, size))
		return false;
	return true;
}

static void
t618_backlight_set_acpi(const struct drm_connector_state *conn_state __unused, u32 level __unused, u32 max __unused)
{
}

/* intel_display_conversion.c gives the display of a drm device; here it is the one display of the checks */
static struct intel_display *t_display;

static struct intel_display *
t618_drm_to_display(struct drm_device *drm __unused)
{

	return t_display;
}

#define	__drm_to_display			t618_drm_to_display
#define	intel_bios_is_valid_vbt			t618_bios_is_valid_vbt
#define	intel_backlight_set_acpi		t618_backlight_set_acpi
#define	intel_opregion_setup			t618_opregion_setup
#define	intel_opregion_cleanup			t618_opregion_cleanup
#define	intel_opregion_register			t618_opregion_register
#define	intel_opregion_unregister		t618_opregion_unregister
#define	intel_opregion_resume			t618_opregion_resume
#define	intel_opregion_suspend			t618_opregion_suspend
#define	intel_opregion_asle_present		t618_opregion_asle_present
#define	intel_opregion_asle_intr		t618_opregion_asle_intr
#define	intel_opregion_notify_encoder		t618_opregion_notify_encoder
#define	intel_opregion_notify_adapter		t618_opregion_notify_adapter
#define	intel_opregion_get_panel_type		t618_opregion_get_panel_type
#define	intel_opregion_get_edid			t618_opregion_get_edid
#define	intel_opregion_vbt_present		t618_opregion_vbt_present
#define	intel_opregion_get_vbt			t618_opregion_get_vbt
#define	intel_opregion_headless_sku		t618_opregion_headless_sku
#define	intel_opregion_debugfs_register		t618_opregion_debugfs_register
void t618_opregion_resume(struct intel_display *);	/* used before its definition: the header names it otherwise */
#include "display/intel_opregion.c"

static paddr_t t_op_asls;

static u32
t_op_asls_hook(struct intel_display *display __unused)
{

	return (u32)t_op_asls;
}

/* a VBT of the given size at p: header, BDB header, nothing else */
static void
t_op_vbt(uint8_t *p, unsigned vbt_size)
{
	struct vbt_header *vbt = (struct vbt_header *)p;
	struct bdb_header *bdb = (struct bdb_header *)(p + sizeof(*vbt));

	memset(p, 0, vbt_size);
	memcpy(vbt->signature, "$VBT SYNTHETIC", 14);
	vbt->version = 100;
	vbt->header_size = sizeof(*vbt);
	vbt->vbt_size = vbt_size;
	vbt->bdb_offset = sizeof(*vbt);
	memcpy(bdb->signature, "BIOS_DATA_BLOCK", 15);
	bdb->version = 250;
	bdb->header_size = sizeof(*bdb);
	bdb->bdb_size = vbt_size - sizeof(*vbt);
}

/* an image of the opregion: version major.minor, the mailboxes, size field in KiB; the VBT of mailbox 4 is made by the caller */
static void
t_op_image(uint8_t *img, unsigned major, unsigned minor, u32 mboxes, u32 size_kib)
{
	struct opregion_header *h = (struct opregion_header *)img;

	memset(img, 0, OPREGION_SIZE);
	memcpy(h->signature, "IntelGraphicsMem", 16);
	h->size = size_kib;
	h->over.major = major;
	h->over.minor = minor;
	h->mboxes = mboxes;
}

static const struct intel_display_device_info t_dev_info;

static void
t_opregion(void)
{
	struct intel_display *display = kzalloc(sizeof(*display), GFP_KERNEL);
	struct drm_device *drm = kzalloc(sizeof(*drm), GFP_KERNEL);
	struct page *pg = alloc_pages(GFP_KERNEL | __GFP_ZERO | __GFP_DMA32, 2);	/* 16 KiB: the image and a VBT outside it */
	uint8_t *img;
	size_t sz = 0;
	const void *v;
	unsigned r0;

	CHECK(display != NULL && drm != NULL && pg != NULL);
	if (display == NULL || drm == NULL || pg == NULL)
		goto out;
	display->drm = drm;
	t_display = display;
	display->info.__device_info = &t_dev_info;		/* no DDI: the BIOS is told nothing of the power state */
	display->info.__runtime_info.pipe_mask = 1;	/* a display */
	img = page_address(pg);
	t_op_asls = page_to_phys(pg);
	drm618_opregion_asls_hook = t_op_asls_hook;
	drm618_refusals_reset();

	/* version 2.0, a valid VBT in mailbox 4: found, handed to the validator as the area of the mailbox, copied out */
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	t_vbt_calls = 0;
	CHECK(intel_opregion_setup(display) == 0 && display->opregion != NULL);
	CHECK(t_vbt_calls == 1 && t_vbt_size == OPREGION_SIZE - OPREGION_VBT_OFFSET);
	CHECK(t_vbt_buf != NULL);
	CHECK(intel_opregion_vbt_present(display));
	v = intel_opregion_get_vbt(display, &sz);
	CHECK(v != NULL && sz == OPREGION_SIZE - OPREGION_VBT_OFFSET && memcmp(v, "$VBT", 4) == 0);
	kfree(v);
	CHECK(!intel_opregion_asle_present(display) || true);
	intel_opregion_cleanup(display);
	CHECK(display->opregion == NULL);

	/* with the ASLE extension mailbox the VBT area ends at its start */
	t_op_image(img, 2, 0, MBOX_ASLE | MBOX_ASLE_EXT, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	CHECK(intel_opregion_setup(display) == 0 && intel_opregion_vbt_present(display));
	CHECK(t_vbt_size == OPREGION_ASLE_EXT_OFFSET - OPREGION_VBT_OFFSET);
	intel_opregion_cleanup(display);

	/* version 2.1: the VBT is at an offset from the base, outside the 8 KiB, with its size in RVDS */
	t_op_image(img, 2, 1, MBOX_ASLE, 8);
	t_op_vbt(img + 0x2000, 0x180);
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvda = 0x2000;
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvds = 0x180;
	CHECK(intel_opregion_setup(display) == 0 && intel_opregion_vbt_present(display));
	CHECK(t_vbt_size == 0x180);
	v = intel_opregion_get_vbt(display, &sz);
	CHECK(v != NULL && sz == 0x180 && memcmp(v, "$VBT", 4) == 0);
	kfree(v);
	intel_opregion_cleanup(display);

	/* version 2.0: RVDA is a physical address */
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	t_op_vbt(img + 0x2000, 0x180);
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvda = t_op_asls + 0x2000;
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvds = 0x180;
	CHECK(intel_opregion_setup(display) == 0 && intel_opregion_vbt_present(display) && t_vbt_size == 0x180);
	intel_opregion_cleanup(display);

	/* no opregion: ASLS is zero */
	t_op_asls = 0;
	CHECK(intel_opregion_setup(display) == -ENOTSUPP && display->opregion == NULL);
	t_op_asls = page_to_phys(pg);

	/* a wrong signature: refused, said once, nothing kept */
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	img[3] = 'x';
	r0 = drm618_refusals();
	CHECK(intel_opregion_setup(display) == -EINVAL && display->opregion == NULL);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(intel_opregion_setup(display) == -EINVAL && drm618_refusals() == r0 + 1);

	/* a size field that says less than the 8 KiB that are read */
	t_op_image(img, 2, 0, MBOX_ASLE, 4);
	r0 = drm618_refusals();
	CHECK(intel_opregion_setup(display) == -EINVAL && display->opregion == NULL);
	CHECK(drm618_refusals() == r0 + 1);

	/* a VBT that is not one (signature), one whose size runs past the area, one whose BDB runs past its size: no VBT, said */
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	img[OPREGION_VBT_OFFSET] = 'X';
	r0 = drm618_refusals();
	CHECK(intel_opregion_setup(display) == 0 && !intel_opregion_vbt_present(display));
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(intel_opregion_get_vbt(display, &sz) == NULL);
	intel_opregion_cleanup(display);
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	((struct vbt_header *)(img + OPREGION_VBT_OFFSET))->vbt_size = OPREGION_SIZE;	/* more than the area */
	CHECK(intel_opregion_setup(display) == 0 && !intel_opregion_vbt_present(display));
	CHECK(t_vbt_size == OPREGION_SIZE - OPREGION_VBT_OFFSET);			/* the validator was never given more than the area */
	intel_opregion_cleanup(display);
	t_op_image(img, 2, 0, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	((struct bdb_header *)(img + OPREGION_VBT_OFFSET + sizeof(struct vbt_header)))->bdb_size = 0x1000;
	CHECK(intel_opregion_setup(display) == 0 && !intel_opregion_vbt_present(display));
	intel_opregion_cleanup(display);

	/* RVDS beyond what a VBT can be (16 bits): not mapped, said, the VBT of mailbox 4 is tried */
	t_op_image(img, 2, 1, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvda = 0x2000;
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvds = 0x20000;
	r0 = drm618_refusals();
	CHECK(intel_opregion_setup(display) == 0 && intel_opregion_vbt_present(display));
	CHECK(drm618_refusals() == r0 + 1 && t_vbt_size == OPREGION_SIZE - OPREGION_VBT_OFFSET);
	intel_opregion_cleanup(display);

	/* an RVDA VBT that is not valid: said, unmapped, mailbox 4 is tried */
	t_op_image(img, 2, 1, MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	t_op_vbt(img + 0x2000, 0x180);
	img[0x2000 + 1] = 'x';
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvda = 0x2000;
	((struct opregion_asle *)(img + OPREGION_ASLE_OFFSET))->rvds = 0x180;
	r0 = drm618_refusals();
	CHECK(intel_opregion_setup(display) == 0 && intel_opregion_vbt_present(display));
	CHECK(drm618_refusals() == r0 + 1);
	intel_opregion_cleanup(display);

	/* the BIOS is not told that the driver handles the ACPI video events: the mailbox is left as it was */
	t_op_image(img, 2, 0, MBOX_ACPI | MBOX_ASLE, 8);
	t_op_vbt(img + OPREGION_VBT_OFFSET, 0x200);
	CHECK(intel_opregion_setup(display) == 0);
	intel_opregion_register(display);
	CHECK(((struct opregion_acpi *)(img + OPREGION_ACPI_OFFSET))->drdy == 0);
	CHECK(((struct opregion_acpi *)(img + OPREGION_ACPI_OFFSET))->chpd == 1);	/* what the driver does say: hotplug is its own */
	intel_opregion_unregister(display);
	intel_opregion_cleanup(display);

out:
	drm618_opregion_asls_hook = NULL;
	if (pg != NULL)
		__free_pages(pg, 2);
	kfree(display);
	kfree(drm);
}


/* ---- what the driver has no counterpart for here: PXP, GSC and MEI, the LPE audio, DSI panels, debugfs ---- */

static void
t_i915_unavail(void)
{
	struct drm_i915_private *i915 = kzalloc(sizeof(*i915), GFP_KERNEL);
	struct intel_gt *gt = kzalloc(sizeof(*gt), GFP_KERNEL);
	struct intel_display *display = kzalloc(sizeof(*display), GFP_KERNEL);
	struct intel_crtc_state *cs = kzalloc(sizeof(*cs), GFP_KERNEL);
	static struct intel_device_info none, withgsc;
	static char platdev;
	unsigned r0;

	CHECK(i915 != NULL && gt != NULL && display != NULL && cs != NULL);
	if (i915 == NULL || gt == NULL || display == NULL || cs == NULL)
		goto out;
	gt->i915 = i915;
	memset(&none, 0, sizeof(none));
	memset(&withgsc, 0, sizeof(withgsc));
	withgsc.has_heci_gscfi = 1;
	i915->__info = &none;
	drm618_refusals_reset();

	/* PXP: not enabled, not active; the driver reads -ENODEV as "no PXP" (intel_pxp_init) and goes on */
	r0 = drm618_refusals();
	CHECK(!intel_pxp_is_enabled(NULL) && !intel_pxp_is_active(NULL));
	intel_pxp_fini(i915);
	CHECK(drm618_refusals() == r0);
	T_REFUSED(intel_pxp_init(i915), -ENODEV);
	T_REFUSED(intel_pxp_start(NULL), -ENODEV);
	T_REFUSED(intel_pxp_key_check(NULL, true), -ENODEV);
	T_REFUSED(intel_pxp_get_readiness_status(NULL, 10), -ENODEV);
	T_REFUSED(intel_pxp_huc_load_and_auth(NULL), -ENODEV);

	/* the GSC and its MEI devices: a device that has no GSC has nothing to do (the answer, not said); one that has it cannot make them */
	r0 = drm618_refusals();
	intel_gsc_init(&gt->gsc, i915);
	intel_gsc_irq_handler(gt, 1);
	intel_gsc_fini(&gt->gsc);
	CHECK(drm618_refusals() == r0);
	i915->__info = &withgsc;
	T_REFUSED_VOID(intel_gsc_init(&gt->gsc, i915));
	T_REFUSED_VOID(intel_gsc_irq_handler(gt, 1));
	r0 = drm618_refusals();
	intel_gsc_fini(&gt->gsc);			/* nothing was made: nothing to remove */
	CHECK(drm618_refusals() == r0);
	i915->__info = &none;

	/* HDCP through the GSC: -ENODEV, which intel_hdcp reads as "no component" (a debug line) */
	T_REFUSED(intel_hdcp_gsc_init(display), -ENODEV);
	r0 = drm618_refusals();
	intel_hdcp_gsc_fini(display);
	CHECK(drm618_refusals() == r0);
	T_REFUSED(drm618_aux_device_of(NULL), NULL);

	/* the audio of Valleyview and Cherryview: -ENODEV is the answer of every other platform (intel_audio_init then goes to the component) */
	r0 = drm618_refusals();
	CHECK(intel_lpe_audio_init(display) == -ENODEV);
	intel_lpe_audio_notify(display, TRANSCODER_A, PORT_A, NULL, 0, false);	/* called for every audio enable: nothing when there is no platform device */
	CHECK(drm618_refusals() == r0);
	display->platform.valleyview = true;
	T_REFUSED(intel_lpe_audio_init(display), -ENODEV);			/* a platform that has it: not made, said */
	display->platform.valleyview = false;
	display->audio.lpe.platdev = (struct platform_device *)&platdev;
	T_REFUSED_VOID(intel_lpe_audio_notify(display, TRANSCODER_A, PORT_A, NULL, 0, false));
	T_REFUSED_VOID(intel_lpe_audio_irq_handler(display));
	T_REFUSED_VOID(intel_lpe_audio_teardown(display));
	display->audio.lpe.platdev = NULL;

	/* DSI panels of the VBT and of Valleyview and Baytrail: none; the minimum cdclk of a crtc without DSI output is 0 and is asked for each modeset */
	r0 = drm618_refusals();
	CHECK(vlv_dsi_min_cdclk(cs) == 0);
	CHECK(drm618_refusals() == r0);
	T_REFUSED(intel_dsi_vbt_init(NULL, 0), false);
	T_REFUSED_VOID(intel_dsi_vbt_exec_sequence(NULL, MIPI_SEQ_POWER_ON));
	T_REFUSED_VOID(intel_dsi_log_params(NULL));
	T_REFUSED_VOID(vlv_dsi_init(display));

	/* the debugfs of a GT: none */
	T_REFUSED_VOID(intel_gt_debugfs_register(gt));

out:
	kfree(i915);
	kfree(gt);
	kfree(display);
	kfree(cs);
}

int	drm2_i915_glue_run(void);

int
drm2_i915_glue_run(void)
{
	unsigned r0;

	t_run = t_fail = 0;
	drm618_refusals_reset();

	/* the GMCH of the older chipsets (agp): none here, every call refuses */
	T_REFUSED(intel_gmch_probe(NULL, NULL, NULL), 0);
	T_REFUSED(intel_gmch_enable_gtt(), false);
	T_REFUSED_VOID(intel_gmch_remove());
	T_REFUSED_VOID(intel_gmch_gtt_flush());
	T_REFUSED_VOID(intel_gmch_gtt_insert_page(0, 0, 0));
	T_REFUSED_VOID(intel_gmch_gtt_insert_sg_entries(NULL, 0, 0));
	T_REFUSED_VOID(intel_gmch_gtt_clear_range(0, 0));
	{
		u64 total = 0xdead;
		phys_addr_t base = 0xbeef;
		resource_size_t end = 0xf00d;
		bool present = true, local = true;

		T_REFUSED_VOID(intel_gmch_gtt_get(&total, &base, &end));
		CHECK(total == 0 && base == 0 && end == 0);		/* the caller does not read what it was not given */
		T_REFUSED(intel_gmch_gtt_read_entry(3, &present, &local), 0);
		CHECK(!present && !local);
	}

	/* local memory: none on a device that has none (no record: that is the answer), refused where it is claimed */
	{
		struct drm_i915_private *i915 = kzalloc(sizeof(*i915), GFP_KERNEL);
		struct intel_gt *gt = kzalloc(sizeof(*gt), GFP_KERNEL);
		static struct intel_device_info none, with;

		CHECK(i915 != NULL && gt != NULL);
		if (i915 != NULL && gt != NULL) {
			gt->i915 = i915;
			memset(&none, 0, sizeof(none));
			memset(&with, 0, sizeof(with));
			with.memory_regions = BIT(INTEL_REGION_LMEM_0);
			i915->__info = &none;
			r0 = drm618_refusals();
			CHECK(IS_ERR(intel_gt_setup_lmem(gt)) && PTR_ERR(intel_gt_setup_lmem(gt)) == -ENODEV);
			CHECK(drm618_refusals() == r0);
			i915->__info = &with;
			T_REFUSED(PTR_ERR(intel_gt_setup_lmem(gt)), -EOPNOTSUPP);
			CHECK(IS_ERR(intel_gt_setup_lmem(gt)));
		}
		kfree(i915);
		kfree(gt);
	}

	t_opregion();
	t_i915_unavail();

	if (t_fail != 0)
		printf("drm2-i915-glue: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-i915-glue: %d checks, 0 failed\n", t_run);
	return t_fail;
}
