/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/drm/i915/display/intel_dmc.c and gt/uc/intel_uc_fw.c (what they do
 * after a failed request) and the shared linux_firmware.c of NetBSD (BSD); the GPL original was not read.
 *
 * request_firmware for the 6.18 sources (linux/firmware.h of the layer turns the name into this one).  The image is
 * looked for as <driver>/<image> below the directories of hw.firmware.path, the driver being the cfdriver of
 * the device (the cfdriver, i915kms for the i915 driver): the shared request_firmware does the loading, this one checks the name first (an image
 * name that leaves the directory is refused without a try) and says on the console, for each request that
 * fails, which image of which driver was not found and why: the 6.18 driver goes on without some of them, and
 * the person who reads the log must be able to tell which file to put where.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <linux/errno.h>
#include <linux/firmware.h>

#include <drm618_fwpath.h>

static volatile unsigned firmware_misses;

unsigned
drm618_firmware_misses(void)
{

	return atomic_load_relaxed(&firmware_misses);
}

static void
firmware_miss(const char *drvname, const char *image, int error, bool tried, bool quiet)
{

	atomic_inc_uint(&firmware_misses);
	if (quiet)
		return;
	if (tried)
		printf("drm618: firmware %s of %s not loaded (%d): looked for %s/%s below hw.firmware.path\n",
		    image, drvname, error, drvname, image);
	else
		printf("drm618: firmware %s of %s refused (%d): not a name of an image\n",
		    image != NULL ? image : "(none)", drvname, error);
}

static int
request(const struct firmware **fwp, const char *image, struct device *dev, bool quiet)
{
	char rel[256];
	const char *drvname;
	int error;

	*fwp = NULL;
	if (dev == NULL) {
		firmware_miss("(no device)", image, -EINVAL, false, quiet);
		return -EINVAL;
	}
	drvname = device_cfdriver(dev)->cd_name;
	error = drm618_firmware_relpath(rel, sizeof(rel), drvname, image);
	if (error != 0) {
		firmware_miss(drvname, image, error, false, quiet);
		return error;
	}
	error = quiet ? linux_firmware_request_nowarn(fwp, image, dev) : linux_request_firmware(fwp, image, dev);
	if (error != 0) {
		*fwp = NULL;
		firmware_miss(drvname, rel + strlen(drvname) + 1, error, true, quiet);
	}
	return error;
}

int
drm618_request_firmware(const struct firmware **fwp, const char *image, struct device *dev)
{

	return request(fwp, image, dev, false);
}

int
drm618_firmware_request_nowarn(const struct firmware **fwp, const char *image, struct device *dev)
{

	return request(fwp, image, dev, true);
}
