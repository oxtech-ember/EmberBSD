/* Origin: EmberBSD; AI-assisted native DRM identity interface. */
/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DRM_NATIVE_SYSCTL_H_
#define _DRM_NATIVE_SYSCTL_H_

struct drm_device;

int drm_sysctl_identity_register(struct drm_device *);
void drm_sysctl_identity_unregister(struct drm_device *);

#endif
