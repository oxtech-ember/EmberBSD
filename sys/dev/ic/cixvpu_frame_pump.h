/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_FRAME_PUMP_H_
#define _DEV_IC_CIXVPU_FRAME_PUMP_H_

#include <dev/ic/cixvpu_prepare.h>

enum cixvpu_pump_kind {
	CIX_PUMP_WAIT, CIX_PUMP_PROGRESS, CIX_PUMP_INPUT_RETURN,
	CIX_PUMP_COMPLETE, CIX_PUMP_EVENT, CIX_PUMP_CONFIGURED
};
struct cixvpu_pump_result {
	enum cixvpu_pump_kind kind;
	struct cixvpu_queue_event event; /* CIX_PUMP_EVENT only */
	size_t bytes;                   /* CIX_PUMP_COMPLETE only */
	bool keyframe;
};
struct cixvpu_stream_settings {
	uint32_t fps_q16, bitrate, gop;
	enum cixvpu_command_hevc_main_level level;
};
enum cixvpu_setup_step {
	CIX_SETUP_NONE, CIX_SETUP_JOB, CIX_SETUP_NAL, CIX_SETUP_PROFILE,
	CIX_SETUP_PFRAMES, CIX_SETUP_BFRAMES, CIX_SETUP_GO, CIX_SETUP_RATE,
	CIX_SETUP_CBR, CIX_SETUP_DONE
};
struct cixvpu_frame_pump {
	struct cixvpu_prepared *owner;
	int (*notify)(void *);
	void *cookie;
	uint8_t *coded;
	size_t capacity, filled;
	int error;
	struct cixvpu_stream_settings settings;
	enum cixvpu_setup_step setup;
	bool awaiting, one_frame_jobs;
	bool started, active, send_output, send_input;
	bool read_output, read_input, output_end, input_done, keyframe, picture;
};

/*
 * First non-drain submit only. Caller supplies the full negotiated NV12 from
 * the live source ticket and its checked firmware/layout plan. Read-only image,
 * pin, plan, NV12 and handle slots must remain stable and mutually disjoint
 * from all writable storage through this call. Initially both outputs are
 * NULL. The prepared owner is synchronized but not visible to hardware.
 * If cleanup itself fails, the remaining handle is retained for the caller.
 */
int cixvpu_frame_prepare_first(bus_dma_tag_t, bus_dma_tag_t,
    const struct cixvpu_fw_plan *, const void *, size_t, const uint8_t[32],
    const void *, size_t, struct cixvpu_dma **, struct cixvpu_prepared **);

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
/* Configure before the first frame on a newly booted owner. A controller
 * which already configured that owner can start first() directly. The GO
 * reply must report RUNNING. Serial SET_OPTION confirmations may omit the
 * index, per protocol. INPUT/PARAM acknowledges no configuration. Scheduler
 * events (e.g. JOB_DEQUEUED/SWITCH_OUT) are returned to the session owner. */
int cixvpu_frame_pump_configure(struct cixvpu_frame_pump *,
    const struct cixvpu_stream_settings *);
int cixvpu_frame_pump_first(struct cixvpu_frame_pump *, void *, size_t);
int cixvpu_frame_pump_next(struct cixvpu_frame_pump *, const void *, size_t,
    uint64_t, bool, void *, size_t);
int cixvpu_frame_pump_step(struct cixvpu_frame_pump *, struct cixvpu_pump_result *);
#endif
