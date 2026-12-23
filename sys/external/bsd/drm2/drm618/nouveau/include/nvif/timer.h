/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
#ifndef _EMBERBSD_NVIF_TIMER_H_
#define _EMBERBSD_NVIF_TIMER_H_
#include <nvif/os.h>

struct nvif_device;

/* A wait bounded by the timer of the GPU; see nvif/timer.c. */
struct nvif_timer_wait {
	struct nvif_device *device;
	u64 limit;			/* ns */
	u64 time0;			/* Timer at the first test. */
	u64 time1;			/* Timer at the last change. */
	int reads;			/* Reads without a change. */
};

void nvif_timer_wait_init(struct nvif_device *, u64 nsec,
    struct nvif_timer_wait *);
/* Elapsed ns, or -ETIMEDOUT. */
s64 nvif_timer_wait_test(struct nvif_timer_wait *);

/*
 * Run the statements again and again until they break out, for msec
 * milliseconds at most.  The value is negative after a timeout.
 */
#define nvif_msec(device, msec, stmts...) ({				\
	struct nvif_timer_wait _wait;					\
	s64 _elapsed = 0;						\
									\
	nvif_timer_wait_init((device), (msec) * 1000000ULL, &_wait);	\
	do {								\
		stmts							\
	} while ((_elapsed = nvif_timer_wait_test(&_wait)) >= 0);	\
	_elapsed;							\
})

#endif
