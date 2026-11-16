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

#include <drm618_refused.h>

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

	if (t_fail != 0)
		printf("drm2-i915-glue: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-i915-glue: %d checks, 0 failed\n", t_run);
	return t_fail;
}
