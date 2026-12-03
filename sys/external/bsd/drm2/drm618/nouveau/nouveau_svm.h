/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NOUVEAU_SVM_HOST_H_
#define _EMBERBSD_NOUVEAU_SVM_HOST_H_
#include <nvif/os.h>

struct drm_device;
struct drm_file;
struct nouveau_drm;
struct nouveau_svmm;

/* This profile provides VM_BIND without the Linux HMM ioctls. */
#if IS_ENABLED(CONFIG_DRM_NOUVEAU_SVM)
#error The EmberBSD Blackwell profile requires its native HMM implementation to enable SVM.
#endif

static inline void
nouveau_svm_init(struct nouveau_drm *drm)
{
	(void)drm;
}

static inline void
nouveau_svm_fini(struct nouveau_drm *drm)
{
	(void)drm;
}

static inline void
nouveau_svm_suspend(struct nouveau_drm *drm)
{
	(void)drm;
}

static inline void
nouveau_svm_resume(struct nouveau_drm *drm)
{
	(void)drm;
}

static inline int
nouveau_svmm_init(struct drm_device *device, void *data, struct drm_file *file)
{
	(void)device;
	(void)data;
	(void)file;
	return -ENOSYS;
}

static inline void
nouveau_svmm_fini(struct nouveau_svmm **state)
{
	(void)state;
}

static inline int
nouveau_svmm_join(struct nouveau_svmm *state, u64 instance)
{
	(void)state;
	(void)instance;
	return 0;
}

static inline void
nouveau_svmm_part(struct nouveau_svmm *state, u64 instance)
{
	(void)state;
	(void)instance;
}

static inline int
nouveau_svmm_bind(struct drm_device *device, void *data, struct drm_file *file)
{
	(void)device;
	(void)data;
	(void)file;
	return -ENOSYS;
}
#endif
