/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 EmberBSD contributors.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Entry points of the nouveau display code that have nothing to do on a
 * GB20x: the pre-NV50 display and the EDID of an ACPI panel.
 */

#include <sys/cdefs.h>

#include <linux/kernel.h>

#include <drm/drm_crtc.h>

#include "nouveau_drv.h"
#include "nouveau_acpi.h"
#include "dispnv04/disp.h"

void *
nouveau_acpi_edid(struct drm_device *dev, struct drm_connector *connector)
{

	return NULL;
}

int
nv04_display_create(struct drm_device *dev)
{

	return -ENODEV;
}

int
nv04_tv_identify(struct drm_device *dev, int i2c_index)
{

	return -ENODEV;
}
