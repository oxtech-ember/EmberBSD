/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>


#include "cixvpu_queue.h"

int
main(void)
{
	struct cixvpu_queue left = {0}, right = {0};
	struct cixvpu_ticket batch[CIXVPU_QUEUE_MAX];
	struct cixvpu_ticket first, second, other, old, unused;
	unsigned int index, i, pass;

	assert(cixvpu_queue_configure(&left, 101, 3) == 0);
	assert(cixvpu_queue_configure(&right, 102, 2) == 0);
	assert(cixvpu_queue_put(&left, 2) == 0);
	assert(cixvpu_queue_put(&left, 2) == EBUSY);
	assert(cixvpu_queue_put(&left, 3) == EINVAL);
	assert(cixvpu_queue_put(&left, 1) == 0);
	assert(cixvpu_queue_put(&right, 0) == 0);
	assert(cixvpu_queue_take(&left, &first) == 0 && first.index == 2);
	assert(cixvpu_queue_take(&left, &second) == 0 && second.index == 1);
	assert(cixvpu_queue_take(&right, &other) == 0);
	unused = other;
	assert(cixvpu_queue_take(&left, &unused) == EAGAIN);
	assert(other.owner == unused.owner && other.sequence == unused.sequence &&
	    other.index == unused.index);
	assert(cixvpu_queue_cancel(&left) == EBUSY);
	assert(cixvpu_queue_configure(&left, 103, 1) == EBUSY);
	assert(cixvpu_queue_complete(&left, &other) == EINVAL);
	assert(cixvpu_queue_complete(&left, &second) == 0);
	assert(cixvpu_queue_complete(&left, &second) == EINVAL);
	assert(cixvpu_queue_complete(&left, &first) == 0);
	assert(cixvpu_queue_get(&left, &index) == 0 && index == 1);
	assert(cixvpu_queue_get(&left, &index) == 0 && index == 2);
	assert(cixvpu_queue_get(&left, &index) == EAGAIN);
	assert(cixvpu_queue_put(&left, 2) == 0);
	old = first;
	assert(cixvpu_queue_take(&left, &first) == 0);
	assert(cixvpu_queue_complete(&left, &old) == EINVAL);
	assert(cixvpu_queue_complete(&left, &first) == 0);
	assert(cixvpu_queue_cancel(&left) == 0);
	assert(cixvpu_queue_configure(&left, 103, 1) == 0);
	assert(cixvpu_queue_get(&left, &index) == EAGAIN);
	assert(cixvpu_queue_complete(&left, &old) == EINVAL);
	assert(cixvpu_queue_cancel(&right) == EBUSY);
	assert(cixvpu_queue_complete(&right, &other) == 0);
	assert(cixvpu_queue_get(&right, &index) == 0 && index == 0);
	assert(cixvpu_queue_configure(&left, 110, CIXVPU_QUEUE_MAX) == 0);
	for (pass = 0; pass < 1000; pass++) {
		for (i = 0; i < CIXVPU_QUEUE_MAX; i++)
			assert(cixvpu_queue_put(&left, i) == 0);
		for (i = 0; i < CIXVPU_QUEUE_MAX; i++) {
			assert(cixvpu_queue_take(&left, &batch[i]) == 0);
			assert(batch[i].index == i && batch[i].owner == left.owner);
		}
		for (i = CIXVPU_QUEUE_MAX; i > 0; i--)
			assert(cixvpu_queue_complete(&left, &batch[i - 1]) == 0);
		for (i = CIXVPU_QUEUE_MAX; i > 0; i--) {
			assert(cixvpu_queue_get(&left, &index) == 0);
			assert(index == i - 1);
		}
	}
	assert(cixvpu_queue_configure(&left, 0, 1) == EINVAL);
	assert(cixvpu_queue_configure(&left, 110, CIXVPU_QUEUE_MAX + 1) == EINVAL);
	left.sequence = UINT64_MAX;
	assert(cixvpu_queue_put(&left, 0) == 0);
	assert(cixvpu_queue_take(&left, &unused) == EOVERFLOW);
	assert(left.pending.count == 1 && left.active == 0);
	assert(cixvpu_queue_cancel(&left) == 0);
	assert(cixvpu_queue_configure(&left, 110, 0) == 0);
	assert(cixvpu_queue_put(&left, 0) == EINVAL);
	puts("per-queue ownership, completion order, reuse and isolation passed");
	return 0;
}
