/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: drm618_virtiogpu_module.c and
 * drm618_module.c of this tree (the module pattern); the GPL original was not
 * read.
 *
 * Module of the i915 driver of Linux 6.18.  Only the frame is here: the driver
 * is not connected to the kernel yet (no autoconfiguration glue, calls that
 * the layer does not define), so loading is refused, once on the console
 * and with an error code, instead of running code that cannot work.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/module.h>
#include <sys/systm.h>

MODULE(MODULE_CLASS_DRIVER, i915drm618, "drmkms618");

static int
i915drm618_modcmd(modcmd_t cmd, void *arg __unused)
{

	switch (cmd) {
	case MODULE_CMD_INIT:
		printf("i915drm618: the driver is not connected yet, not loaded\n");
		return ENOTSUP;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
