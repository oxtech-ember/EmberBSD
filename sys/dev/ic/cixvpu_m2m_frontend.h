/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_FRONTEND_H_
#define _DEV_IC_CIXVPU_M2M_FRONTEND_H_

#include <dev/ic/cixvpu_m2m_format.h>
#include <dev/ic/cixvpu_m2m_stream.h>

struct cixvpu_m2m_frontend;
struct cixvpu_m2m_file;
struct video_m2m_hw_if;

struct cixvpu_m2m_submission {
	struct cixvpu_m2m_job job;
	struct cixvpu_m2m_format layout;
	struct timeval timestamp;
	size_t input_size, capture_size;
	uint32_t fps_q16, bitrate, gop_size;
	uint32_t hevc_level; /* V4L2 menu value. The transport encodes it. */
	bool force_idr;
};

/*
 * All callbacks run in process context outside frontend locks. open and
 * submit must not wait for a completion or for device admission. A successful
 * submit owns the indicated tickets until returned separately. Copy the
 * submission if needed after the call. EAGAIN accepts neither ticket: call
 * front_ready when capacity returns. Other errors accept neither ticket.
 *
 * quiesce stops this session and joins its callbacks, including deferred
 * capacity notifications. Return zero only if no ownership or callback can
 * remain until the next submit. On error the frontend keeps the session and
 * its backing alive. release runs exactly once after successful quiesce.
 */
struct cixvpu_m2m_backend {
	const char *driver, *card, *bus;
	int (*open)(void *, struct cixvpu_m2m_file *, void **);
	int (*submit)(void *, const struct cixvpu_m2m_submission *);
	int (*quiesce)(void *);
	void (*release)(void *);
};

/* Borrow immutable ops/layouts and device cookie through successful destroy.
 * Only an attachment with a usable transport publishes this interface. */
int cixvpu_m2m_frontend_create(const struct cixvpu_m2m_backend *, void *,
    const struct cixvpu_m2m_format *, size_t, struct cixvpu_m2m_frontend **);
extern const struct video_m2m_hw_if cixvpu_m2m_frontend_hw_if;
/* Retry retired sessions from device process context outside backend callbacks.
 * Serialize reap/destroy with the owning attachment. Detach video children
 * before destroy; keep the device and transport alive on any error. */
int cixvpu_m2m_frontend_reap(struct cixvpu_m2m_frontend *);
int cixvpu_m2m_frontend_destroy(struct cixvpu_m2m_frontend *);

/* Process context. Publish a return only after the transport stops using that
 * ticket. A failed CAPTURE copy returns the copy error and completes ERROR. */
int cixvpu_m2m_front_read(struct cixvpu_m2m_file *, const struct cixvpu_ticket *,
    void *, size_t);
int cixvpu_m2m_front_output(struct cixvpu_m2m_file *, const struct cixvpu_ticket *,
    bool);
int cixvpu_m2m_front_capture(struct cixvpu_m2m_file *, const struct cixvpu_ticket *,
    const void *, uint32_t, uint32_t);
/* Wake poll and DQBUF for the active request without returning either ticket.
 * A failed device may still own DMA. Successful quiesce recovers the session. */
int cixvpu_m2m_front_error(struct cixvpu_m2m_file *,
    const struct cixvpu_ticket *capture, int);
void cixvpu_m2m_front_ready(struct cixvpu_m2m_file *);
#endif
