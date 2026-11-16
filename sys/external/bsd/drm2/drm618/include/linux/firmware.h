/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the use of request_firmware in dist618/drm/i915; the GPL original was not read.
 *
 * Shadow of the shared <linux/firmware.h> for the 6.18 sources: request_firmware is drm618_request_firmware
 * (drm618_firmware.c), which checks the name and says on the console what was not found; the rest is the shared
 * layer's.  The directory of the images is <firmware path>/<cfdriver of the device>/ (drm618_fwpath.h).
 */
#ifndef _DRM618_LINUX_FIRMWARE_H_
#define _DRM618_LINUX_FIRMWARE_H_

#include_next <linux/firmware.h>

#undef	request_firmware
#define	request_firmware	drm618_request_firmware
#undef	firmware_request_nowarn
#define	firmware_request_nowarn	drm618_firmware_request_nowarn

int	drm618_request_firmware(const struct firmware **, const char *, struct device *);
/* as request_firmware, but the caller wants no warning: the miss is counted (drm618_firmware_misses), not said */
int	drm618_firmware_request_nowarn(const struct firmware **, const char *, struct device *);

#endif
