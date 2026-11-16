/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: none of Linux (an interface of this layer).
 *
 * Refusals: a call of the Linux 6.18 sources that this system cannot do (the paths of
 * rendering: user memory in atomic context, user mappings, the pager of TTM, ...) answers
 * with the error that its declaration allows and writes one record on the console, once
 * for each such function: never a success that did nothing and never a panic.
 *
 *	return DRM618_REFUSE("user mappings are not available yet"), -EOPNOTSUPP;
 *
 * drm618_refusals counts the records written; drm618_refusals_reset forgets which functions
 * have spoken (they speak again at the next call): both are for the checks of the layer.
 */
#ifndef _DRM618_REFUSED_H_
#define _DRM618_REFUSED_H_

#include <sys/stdbool.h>

struct drm618_refusal {
	const char			*name;
	const char			*why;
	volatile unsigned		said;
	struct drm618_refusal		*next;
	bool				note;	/* a call that is answered, with something to say */
};

void		drm618_refuse(struct drm618_refusal *);
unsigned	drm618_refusals(void);
void		drm618_refusals_reset(void);

/* the function that refuses is named in the record */
#define	DRM618_REFUSE(reason)						\
	({								\
		static struct drm618_refusal drm618_r_ =		\
		    { .name = __func__, .why = (reason) };		\
		drm618_refuse(&drm618_r_);				\
	})

/* not a refusal: the call is answered, and what is behind the answer is said once */
#define	DRM618_NOTE(reason)						\
	({								\
		static struct drm618_refusal drm618_r_ =		\
		    { .name = __func__, .why = (reason), .note = true };	\
		drm618_refuse(&drm618_r_);				\
	})

/* the same, naming the call that the sources made when a helper refuses for it */
#define	DRM618_REFUSE_AS(fn, reason)					\
	({								\
		static struct drm618_refusal drm618_r_ =		\
		    { .name = (fn), .why = (reason) };			\
		drm618_refuse(&drm618_r_);				\
	})

#endif	/* _DRM618_REFUSED_H_ */
