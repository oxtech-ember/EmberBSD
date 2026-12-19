/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD (AI-assisted).
 * An interrupt can drain the used ring just before a polling CPU locks it.
 * Run that interleaving without relying on thread or device timing.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#include "virtioreg.h"

struct virtio_softc {
	bool interrupt;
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

static void mutex_enter(bool *);
static void mutex_exit(bool *);

#include "virtio_dequeue.inc"

static void
mutex_enter(bool *lock)
{
	int slot, len;

	assert(!*lock);
	if (device.interrupt) {
		device.interrupt = false;
		assert(virtio_dequeue(&device, &queue, &slot, &len) == 0);
		assert(slot == 1 && len == 42);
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

int
main(void)
{
	struct vring_used *used;
	int slot = -1, len = -1;

	queue.vq_num = 2;
	used = calloc(1, sizeof(*used) + queue.vq_num * sizeof(used->ring[0]));
	assert(used != NULL);
	queue.vq_used = used;

	/* One completion, with the next index at the 16-bit wrap. */
	queue.vq_used_idx = UINT16_MAX;
	used->ring[1].id = 1;
	used->ring[1].len = 42;
	used->idx = 0;
	device.interrupt = true;
	if (virtio_dequeue(&device, &queue, &slot, &len) != ENOENT) {
		fprintf(stderr, "poll consumed a stale slot after interrupt\n");
		return EXIT_FAILURE;
	}
	assert(!device.interrupt && !queue.vq_uring_lock);
	assert(slot == -1 && len == -1 && queue.vq_used_idx == 0);

	/* The next completion must still reach the polling caller. */
	used->ring[0].id = 0;
	used->ring[0].len = 17;
	used->idx = 1;
	assert(virtio_dequeue(&device, &queue, &slot, &len) == 0);
	assert(slot == 0 && len == 17 && queue.vq_used_idx == 1);
	assert(virtio_dequeue(&device, &queue, NULL, NULL) == ENOENT);
	assert(!queue.vq_uring_lock && queue.vq_used_idx == 1);
	free(used);
	return EXIT_SUCCESS;
}
