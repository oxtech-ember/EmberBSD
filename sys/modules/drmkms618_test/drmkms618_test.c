/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD native module wrapper that runs the checks of the 6.18
 * helpers (scheduler, TTM) inside the kernel.  Loading succeeds only if every
 * check passes; results go to the kernel log.
 */

#include <sys/cdefs.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <prop/proplib.h>

MODULE(MODULE_CLASS_MISC, drmkms618_test, "drmkms618,drmkms618_sched,drmkms618_ttm");

int	drm2_lockfix_run(void);
int	drm2_lockfree_run(void);
int	drm2_lockfree_case(int);
int	drm2_lockfree_rcupend(int);
int	drm2_sched_run(void);
int	drm2_ttm_run(void);
int	drm2_gemfb_run(void);
int	drm2_sg_run(void);
int	drm2_dmasg_run(void);
int	drm2_shmem_run(void);
int	drm2_simplekms_run(void);
int	drm2_printf_run(void);
int	drm2_memfill_run(void);
int	drm2_i915_layer_run(void);
int	drm2_i915_layer_c_run(void);
int	drm2_i915_attach_run(void);
int	drm2_i915_checks_run(void);

static int
drmkms618_test_modcmd(modcmd_t cmd, void *arg)
{
	int failed;

	switch (cmd) {
	case MODULE_CMD_INIT:
		/*
		 * lockcase=n: only the check n of drm2-lockfree.c, one that must stop a kernel with
		 * LOCKDEBUG (a guest that is thrown away); modload -i lockcase=n.
		 */
		if (arg != NULL) {
			prop_object_t o = prop_dictionary_get(arg, "lockcase");

			if (o != NULL && prop_object_type(o) == PROP_TYPE_NUMBER)
				return drm2_lockfree_case(
				    (int)prop_number_signed_value(o));
			/* rcupend=n: n deferred frees, no wait (the core is unloaded next) */
			o = prop_dictionary_get(arg, "rcupend");
			if (o != NULL && prop_object_type(o) == PROP_TYPE_NUMBER)
				return drm2_lockfree_rcupend(
				    (int)prop_number_signed_value(o));
		}
		failed = drm2_lockfix_run();
		failed += drm2_lockfree_run();
		failed += drm2_sched_run();
		failed += drm2_ttm_run();
		failed += drm2_gemfb_run();
		failed += drm2_sg_run();
		failed += drm2_dmasg_run();
		failed += drm2_shmem_run();
		failed += drm2_simplekms_run();
		failed += drm2_printf_run();
		failed += drm2_memfill_run();
		failed += drm2_i915_layer_run();
		failed += drm2_i915_layer_c_run();
		failed += drm2_i915_attach_run();
		failed += drm2_i915_checks_run();
		return failed != 0 ? EIO : 0;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
