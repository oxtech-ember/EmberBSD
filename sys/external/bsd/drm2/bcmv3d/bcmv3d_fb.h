/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _BCMV3D_FB_H_
#define _BCMV3D_FB_H_
#include <sys/types.h>
struct bcmv3d_device;
struct drm_device;
struct drm_file;
struct wsdisplay_bootfb_lease;
/*
 * Show the text console on the bound native display and make it the system
 * console. The lease is the closed boot framebuffer. A failure leaves the
 * serial console and the KMS device usable. Giant held. Positive BSD errno.
 */
int bcmv3d_console_attach(struct bcmv3d_device *,
    struct wsdisplay_bootfb_lease *);
/* DRM driver callbacks. The console returns when the DRM master is gone. */
int bcmv3d_console_master_set(struct drm_device *, struct drm_file *, bool);
void bcmv3d_console_master_drop(struct drm_device *, struct drm_file *);
#endif
