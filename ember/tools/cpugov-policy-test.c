/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD; checks for the CPU load governor decisions. */
#include <sys/types.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include "subr_cpugov_policy.h"

/* Feed ticks [from, to) with one state and return the last count. */
static u_int
feed(struct cpugov_history *h, uint32_t from, uint32_t to, bool busy,
    u_int window)
{
	u_int count = 0;
	uint32_t t;

	for (t = from; t != to; t++)
		count = cpugov_policy_add(h, t, busy, window);
	return count;
}

int
main(void)
{
	struct cpugov_history h = { 0, 0 };
	unsigned i;

	/* Ten ticks of window: eight busy ticks raise, seven do not. */
	assert(feed(&h, 100, 107, true, 10) == 7);
	assert(!cpugov_policy_busy(7, 10, false));
	assert(cpugov_policy_add(&h, 107, true, 10) == 8);
	assert(cpugov_policy_busy(8, 10, false));
	/* Half of the window keeps a demand that is up. */
	assert(cpugov_policy_busy(5, 10, true));
	assert(!cpugov_policy_busy(4, 10, true));

	/* The count never passes the window. */
	assert(feed(&h, 108, 200, true, 10) == 10);
	/* Idle ticks push the load out. */
	assert(feed(&h, 200, 205, false, 10) == 5);

	/* A CPU that slept without a tick: the gap is idle time. */
	h.busy = UINT32_MAX;
	h.tick = 1000;
	assert(cpugov_policy_add(&h, 1007, true, 10) == 4);
	h.busy = UINT32_MAX;
	assert(cpugov_policy_add(&h, 1007 + 32, true, 10) == 1);
	assert(cpugov_policy_add(&h, 1007 + 100000, true, 10) == 1);

	/* Short runs between long sleeps never add up to a load. */
	for (i = 0; i < 1000; i++)
		assert(cpugov_policy_add(&h, 200000 + i * 100, true, 10) == 1);

	/* A replayed tick counts once. */
	h.busy = 0;
	h.tick = 5;
	assert(cpugov_policy_add(&h, 5, true, 10) == 1);
	assert(cpugov_policy_add(&h, 5, true, 10) == 1);

	/* The tick counter wraps. */
	h.busy = 0;
	h.tick = UINT32_MAX - 2;
	assert(feed(&h, UINT32_MAX - 1, 6, true, 10) == 8);

	/* The whole history is a window too. */
	assert(feed(&h, 6, 100, true, CPUGOV_WINDOW_MAX) == 32);

	/* The demand lasts the hold time after the last load. */
	assert(cpugov_policy_left(1000, 1000, 1500) == 1500);
	assert(cpugov_policy_left(2499, 1000, 1500) == 1);
	assert(cpugov_policy_left(2500, 1000, 1500) == 0);
	assert(cpugov_policy_left(90000, 1000, 1500) == 0);
	assert(cpugov_policy_left(5, UINT32_MAX - 4, 1500) == 1490);
	puts("PASS: CPU load governor decisions");
	return 0;
}
