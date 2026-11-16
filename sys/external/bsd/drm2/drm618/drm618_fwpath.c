/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: drm618_fwpath.h of this tree and the shared linux_firmware.c of NetBSD (BSD)
 * for the rule of the prefix; the GPL original was not read.
 *
 * The name of a firmware image below the firmware directories: see drm618_fwpath.h.  Compiled into the kernel
 * module and, for the host check, alone.
 */

#ifdef _KERNEL
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#else
#include <errno.h>
#include <string.h>
#endif

#include <drm618_fwpath.h>

int
drm618_firmware_relpath(char *buf, size_t bufsize, const char *drvname, const char *image)
{
	size_t dl, il;
	const char *p, *end;

	if (bufsize > 0)
		buf[0] = '\0';
	if (drvname == NULL || drvname[0] == '\0' || strchr(drvname, '/') != NULL ||
	    image == NULL || image[0] == '\0')
		return -EINVAL;
	dl = strlen(drvname);
	/* "<driver>/" in front of the image name is the driver's own name: it is not repeated */
	if (strncmp(image, drvname, dl) == 0 && image[dl] == '/')
		image += dl + 1;
	if (image[0] == '\0' || image[0] == '/')
		return -EINVAL;
	/* every component must be a name: not empty, not . or .. */
	for (p = image; *p != '\0'; p = end + (*end == '/' ? 1 : 0)) {
		size_t cl;

		end = strchr(p, '/');
		if (end == NULL)
			end = p + strlen(p);
		cl = (size_t)(end - p);
		if (cl == 0 || (cl == 1 && p[0] == '.') || (cl == 2 && p[0] == '.' && p[1] == '.'))
			return -EINVAL;
		if (*end == '/' && end[1] == '\0')
			return -EINVAL;
	}
	il = strlen(image);
	if (dl + 1 + il + 1 > bufsize)
		return -ENAMETOOLONG;
	memcpy(buf, drvname, dl);
	buf[dl] = '/';
	memcpy(buf + dl + 1, image, il + 1);
	return 0;
}
