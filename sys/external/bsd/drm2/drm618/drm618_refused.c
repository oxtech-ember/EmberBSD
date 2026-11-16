/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: none of Linux (an interface of this layer, see
 * include/drm618_refused.h).
 *
 * The record of the refusals: the first call of each refusing function writes a line
 * and puts the function on a list; the checks of the layer count the lines and make the
 * functions speak again.  Lock free: a call may come from an interrupt handler.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/systm.h>

#include <drm618_refused.h>

static struct drm618_refusal *volatile refused_head;
static volatile unsigned refused_records;

void
drm618_refuse(struct drm618_refusal *r)
{
	struct drm618_refusal *head;

	if (atomic_swap_uint(&r->said, 1) != 0)
		return;
	do {
		head = refused_head;
		r->next = head;
	} while (atomic_cas_ptr(&refused_head, head, r) != head);
	atomic_inc_uint(&refused_records);
	if (r->note)
		printf("drm618: %s: %s\n", r->name, r->why);
	else
		printf("drm618: %s refused: %s\n", r->name, r->why);
}

unsigned
drm618_refusals(void)
{

	return atomic_load_relaxed(&refused_records);
}

/* For the checks, in one thread, while no refusing function is called. */
void
drm618_refusals_reset(void)
{
	struct drm618_refusal *r, *next;

	r = atomic_swap_ptr(&refused_head, NULL);
	for (; r != NULL; r = next) {
		next = r->next;
		r->next = NULL;
		atomic_store_relaxed(&r->said, 0);
	}
}
