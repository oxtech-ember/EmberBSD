/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_FRAME_PUMP_H_
#define _DEV_IC_CIXVPU_FRAME_PUMP_H_

#include <dev/ic/cixvpu_prepare.h>

enum cixvpu_pump_kind {
	CIX_PUMP_WAIT, CIX_PUMP_PROGRESS, CIX_PUMP_INPUT_RETURN,
	CIX_PUMP_COMPLETE, CIX_PUMP_EVENT
};
struct cixvpu_pump_result {
	enum cixvpu_pump_kind kind;
	struct cixvpu_queue_event event; /* CIX_PUMP_EVENT only */
	size_t bytes;                   /* CIX_PUMP_COMPLETE only */
	bool keyframe;
};
struct cixvpu_frame_pump {
	struct cixvpu_prepared *owner;
	int (*notify)(void *);
	void *cookie;
	uint8_t *coded;
	size_t capacity, filled;
	int error;
	bool started, active, send_output, send_input;
	bool read_output, read_input, output_end, input_done, keyframe, picture;
};

/* Device-wide serial, externally serialized. No ID wraps or is recycled. */
int cixvpu_frame_identity(uint64_t *, struct cixvpu_queue_identity *);
int cixvpu_frame_tag(uint64_t *, uint64_t *);

/*
 * All calls use serialized thread context. Start with a zeroed pump. Its
 * owner has completed boot and retains its immutable pages and first NV12
 * frame. The session controller owns setup, IRQ/poll deadlines, STOP/FLUSH
 * and quiescence. notify must signal this particular owner synchronously;
 * after a failed doorbell the published message may be device-visible.
 * Inputs, output spans, results and pump must be valid and disjoint.
 * The capture destination remains writable until COMPLETE or quiescence.
 * step performs bounded work. WAIT arms the external wakeup/timer, PROGRESS
 * schedules another step. INPUT_RETURN returns only the source credit.
 * COMPLETE delivers one full access unit after both firmware credits.
 */
int cixvpu_frame_pump_open(struct cixvpu_frame_pump *, struct cixvpu_prepared *,
    const struct cixvpu_queue_identity *, int (*)(void *), void *);
int cixvpu_frame_pump_first(struct cixvpu_frame_pump *, void *, size_t);
int cixvpu_frame_pump_next(struct cixvpu_frame_pump *, const void *, size_t,
    uint64_t, bool, void *, size_t);
int cixvpu_frame_pump_step(struct cixvpu_frame_pump *, struct cixvpu_pump_result *);
#endif
