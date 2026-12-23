/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Telemetry of a GSP-driven GPU as sysctl nodes hw.<device>.*
 * (drm618_nouveau_perf.c): clocks, P-state, temperature, power and the reasons
 * of clock limits, a timed request for the highest P-state, and the hold of
 * the clocks while work is submitted.
 */

#ifndef _DRM618_NOUVEAU_PERF_H_
#define	_DRM618_NOUVEAU_PERF_H_

#include <sys/types.h>

struct nouveau_drm;
struct drm618_nouveau_perf;

/* What the user set: outlives a detach that fails. */
struct drm618_nouveau_perf_keep {
	time_t	boost_end;	/* time_uptime */
	int	level;		/* clock_level */
	int	hold_mode;
	int	hold_ms;
	bool	valid;		/* false: take the defaults */
};

/*
 * NULL when the GPU has no running GSP or the firmware refuses.  The nodes are
 * under the name of the device; keep restores what an earlier detach saved.
 */
struct drm618_nouveau_perf *drm618_nouveau_perf_attach(struct nouveau_drm *,
	    device_t, const struct drm618_nouveau_perf_keep *);
/*
 * Before the firmware stops for a suspend and after it runs again.  Both
 * accept NULL.
 */
void	drm618_nouveau_perf_suspend(struct drm618_nouveau_perf *);
void	drm618_nouveau_perf_resume(struct drm618_nouveau_perf *);
/* Work was submitted to the GPU of this device.  Never waits. */
void	drm618_nouveau_perf_submit(struct nouveau_drm *);
/* Before the GSP goes away; ends a boost.  NULL is accepted. */
void	drm618_nouveau_perf_detach(struct drm618_nouveau_perf *,
	    struct drm618_nouveau_perf_keep *);

#endif	/* _DRM618_NOUVEAU_PERF_H_ */
