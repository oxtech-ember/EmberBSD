/* Origin: EmberBSD - a ring of GT9xx report timestamps for latency work. */
/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _GT9XX_TRACE_H_
#define _GT9XX_TRACE_H_
#include <sys/types.h>
#ifndef _KERNEL
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#endif

#define GT9XX_TRACE_SLOTS	512
/* The longest line: all numbers at their widest, and the newline. */
#define GT9XX_TRACE_LINE	72
#define GT9XX_TRACE_TEXT	((GT9XX_TRACE_SLOTS + 1) * GT9XX_TRACE_LINE)

struct gt9xx_trace_entry {
	uint64_t intr_us, report_us;
	uint16_t x, y;
	bool pressed;
};

struct gt9xx_trace {
	unsigned int count;	/* reports since the ring was cleared */
	struct gt9xx_trace_entry ring[GT9XX_TRACE_SLOTS];
};

void gt9xx_trace_record(struct gt9xx_trace *, uint64_t, uint64_t, bool,
    uint16_t, uint16_t);
size_t gt9xx_trace_format(const struct gt9xx_trace *, char *, size_t);
#endif
