/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the use of request_firmware in dist618/drm/i915 (display/intel_dmc.c, gt/uc/intel_uc_fw.c,
 * display/intel_bios.c) and the shared linux_firmware.c and dev/firmload.c of NetBSD (BSD) for the rule it follows; the
 * GPL original was not read.
 *
 * The name of a firmware image below the directories of hw.firmware.path: <driver>/<image>, where the driver is the
 * name of the cfdriver of the device (i915drm618 for the 6.18 driver) and an image name that begins with "<driver>/"
 * has that part taken off, as the shared request_firmware does.  A pure function, no kernel needed: the host
 * test ember/tests/drm2-firmware-path.sh runs it.
 */
#ifndef _DRM618_FWPATH_H_
#define _DRM618_FWPATH_H_

#ifdef _KERNEL
#include <sys/types.h>
#else
#include <stddef.h>
#endif

/*
 * Write <driver>/<image> to buf.  0, or a negative errno: -EINVAL for an empty or malformed driver name or image
 * name (an absolute image name, an empty or . or .. component), -ENAMETOOLONG if buf is too small (buf then holds
 * an empty string).
 */
int	drm618_firmware_relpath(char *buf, size_t bufsize, const char *drvname, const char *image);

#ifdef _KERNEL
/* the number of requests for a firmware image that failed (and were said on the console) since the module was loaded */
unsigned drm618_firmware_misses(void);
#endif

#endif	/* _DRM618_FWPATH_H_ */
