/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DEV_IC_CIXVPU_M2M_FRAMES_H_
#define _DEV_IC_CIXVPU_M2M_FRAMES_H_

#include <dev/ic/cixvpu_m2m_frontend.h>
#include <dev/ic/cixvpu_frame_pump.h>
#include <dev/ic/cixvpu_hevc_headers.h>

struct cixvpu_m2m_frames {
	struct cixvpu_frame_pump pump;
	struct cixvpu_hevc_headers headers;
	struct cixvpu_m2m_file *file;
	struct cixvpu_m2m_submission request;
	void *coded;
	int error;
	bool active, input_returned;
};

/* Serialized by the engine's process-context worker. Before begin, preload
 * the exact first OUTPUT ticket into the prepared owner. CAPTURE staging
 * must remain valid through completion or confirmed quiescence. next copies
 * only from its own active OUTPUT ticket. On an error, the outer owner
 * reports the failure and retains all outstanding tickets until quiescence. */
int cixvpu_m2m_frames_begin(struct cixvpu_m2m_frames *,
    struct cixvpu_m2m_file *, const struct cixvpu_m2m_submission *,
    struct cixvpu_prepared *, const struct cixvpu_queue_identity *,
    int (*)(void *), void *, void *, size_t);
int cixvpu_m2m_frames_next(struct cixvpu_m2m_frames *,
    const struct cixvpu_m2m_submission *, void *, size_t, uint64_t, void *, size_t);
int cixvpu_m2m_frames_step(struct cixvpu_m2m_frames *, struct cixvpu_pump_result *);
#endif
