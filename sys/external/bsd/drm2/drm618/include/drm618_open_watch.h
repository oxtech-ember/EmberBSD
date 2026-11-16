/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: none of Linux (an interface of this layer).
 *
 * The opens of the DRM device nodes, for a module that has to know when the first client comes (the i915 glue hands the
 * console over then).  A handler is told after each successful open of a node, with its device number; the layer calls it
 * in the context of the opening process, may sleep in it.  remove waits for a handler that runs.  One handler for each
 * cookie.
 */
#ifndef _DRM618_OPEN_WATCH_H_
#define _DRM618_OPEN_WATCH_H_

#include <sys/types.h>

/* 0, EEXIST for a cookie that is watching, ENOMEM */
int	drm618_open_watch_add(void (*)(void *, dev_t), void *);
void	drm618_open_watch_remove(void *);
/* called by the layer after an open that succeeded */
void	drm618_open_watch_notify(dev_t);

#endif	/* _DRM618_OPEN_WATCH_H_ */
