/*-
 * Copyright (c) 2026 The EmberBSD contributors
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _KERN_TC_DELTA_H_
#define _KERN_TC_DELTA_H_

/*
 * A multi-CPU counter read can be a little older than its last windup.
 * A wide counter can distinguish that from a real wrap; a 32-bit counter
 * cannot, so keep its historical modulo behavior.
 */
static inline uint64_t
tc_counter_delta(uint64_t now, uint64_t offset, uint64_t mask,
    uint64_t *backwards)
{
	uint64_t delta;

	delta = (now - offset) & mask;
	*backwards = 0;
	if (mask > UINT32_MAX && delta > mask / 2) {
		*backwards = mask - delta + 1;
		return 0;
	}
	return delta;
}

#endif /* _KERN_TC_DELTA_H_ */
