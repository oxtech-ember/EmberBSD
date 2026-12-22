/* Origin: EmberBSD - a ring of GT9xx report timestamps for latency work. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#ifdef _KERNEL
#include <sys/systm.h>
#else
#include <stdio.h>
#endif
#include "gt9xx_trace.h"

/* The caller serializes: the ring keeps the last GT9XX_TRACE_SLOTS. */
void
gt9xx_trace_record(struct gt9xx_trace *trace, uint64_t intr_us,
    uint64_t report_us, bool pressed, uint16_t x, uint16_t y)
{
	struct gt9xx_trace_entry *entry;

	entry = &trace->ring[trace->count++ % GT9XX_TRACE_SLOTS];
	entry->intr_us = intr_us;
	entry->report_us = report_us;
	entry->pressed = pressed;
	entry->x = x;
	entry->y = y;
}

/* Oldest first.  Returns the length of the text in buf. */
size_t
gt9xx_trace_format(const struct gt9xx_trace *trace, char *buf, size_t size)
{
	const struct gt9xx_trace_entry *entry;
	unsigned int seq;
	size_t len;
	int n;

	n = snprintf(buf, size, "seq intr_us report_us pressed x y\n");
	if (n < 0 || (size_t)n >= size)
		return 0;
	len = n;
	if (trace == NULL)
		return len;
	seq = trace->count > GT9XX_TRACE_SLOTS ?
	    trace->count - GT9XX_TRACE_SLOTS : 0;
	for (; seq != trace->count; seq++) {
		entry = &trace->ring[seq % GT9XX_TRACE_SLOTS];
		n = snprintf(buf + len, size - len, "%u %ju %ju %u %u %u\n",
		    seq, (uintmax_t)entry->intr_us,
		    (uintmax_t)entry->report_us, entry->pressed ? 1 : 0,
		    entry->x, entry->y);
		if (n < 0 || (size_t)n >= size - len) {
			buf[len] = '\0';
			break;
		}
		len += n;
	}
	return len;
}
