/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD (AI-assisted).
 * Polling and interrupt handlers call the same dequeue function.
 * Let one consumer drain the ring just before the other gets the lock.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#include "virtioreg.h"

struct virtio_softc {
	bool compete;
	bool report_len;
};

struct virtqueue {
	struct vring_used *vq_used;
	uint16_t vq_used_idx;
	unsigned int vq_num;
	bool vq_uring_lock;
	struct {
		bool use_indirect;
	} vq_descx[2];
};

static struct virtio_softc device;
static struct virtqueue queue;

#define virtio_rw16(sc, v) (v)
#define virtio_rw32(sc, v) (v)
#define vq_sync_indirect(sc, vq, slot, ops) ((void)(sc))

static void mutex_enter(bool *lock);
static void mutex_exit(bool *lock);

#include "virtio_dequeue.inc"

static void
mutex_enter(bool *lock)
{

	assert(!*lock);
	if (device.compete) {
		int error, slot = -1, len = -1;

		device.compete = false;
		error = virtio_dequeue(&device, &queue, &slot,
		    device.report_len ? &len : NULL);
		assert(error == 0 && slot == 1);
		assert(len == (device.report_len ? 42 : -1));
		assert(!*lock);
	}
	*lock = true;
}

static void
mutex_exit(bool *lock)
{

	assert(*lock);
	*lock = false;
}

static void
check_race(uint16_t start, bool report_len)
{
	struct vring_used *used;
	uint16_t next = start + 1;
	int error, slot = -1, len = -1;

	queue.vq_num = 2;
	used = calloc(1, sizeof(*used) + queue.vq_num * sizeof(used->ring[0]));
	assert(used != NULL);
	queue.vq_used = used;

	/* Only one consumer can claim the last completion. */
	queue.vq_used_idx = start;
	used->ring[1].id = 1;
	used->ring[1].len = 42;
	used->idx = next;
	device.compete = true;
	device.report_len = report_len;
	error = virtio_dequeue(&device, &queue, &slot, report_len ? &len : NULL);
	assert(error == ENOENT);
	assert(!device.compete && !queue.vq_uring_lock);
	assert(slot == -1 && len == -1 && queue.vq_used_idx == next);

	/* The losing consumer can still claim the next completion. */
	used->ring[0].id = 0;
	used->ring[0].len = 17;
	used->idx = ++next;
	error = virtio_dequeue(&device, &queue, &slot, report_len ? &len : NULL);
	assert(error == 0 && slot == 0 && queue.vq_used_idx == next);
	assert(len == (report_len ? 17 : -1));
	error = virtio_dequeue(&device, &queue, NULL, NULL);
	assert(error == ENOENT && !queue.vq_uring_lock);
	assert(queue.vq_used_idx == next);
	free(used);
	queue.vq_used = NULL;
}

int
main(void)
{

	/* ld_virtio_vq_done does not request the length. */
	check_race(1, false);
	/* Also check length output across the 16-bit index wrap. */
	check_race(UINT16_MAX, true);
	return EXIT_SUCCESS;
}
