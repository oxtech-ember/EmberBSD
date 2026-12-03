/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/errno.h>
#include <dev/ic/cixvpu_frame_pump.h>

/* MVE protocol 3, BITSTREAM output flags. */
#define STREAM_EOS         UINT32_C(0x000001)
#define STREAM_FRAME_END   UINT32_C(0x000010)
#define STREAM_SYNC        UINT32_C(0x000020)
#define STREAM_CONFIG      UINT32_C(0x000080)
#define STREAM_ENC_STATS   UINT32_C(0x010000)
#define STREAM_BSEOF       UINT32_C(0x100000)

int
cixvpu_frame_prepare_first(bus_dma_tag_t tag32, bus_dma_tag_t tag64,
    const struct cixvpu_fw_plan *plan, const void *image, size_t image_bytes,
    const uint8_t pin[32], const void *nv12, size_t bytes, struct cixvpu_dma **raw,
    struct cixvpu_prepared **prepared)
{
	struct cixvpu_fw_slot_span y, uv;
	int error, cleanup;

	if (raw == NULL || prepared == NULL || image == NULL || pin == NULL ||
	    nv12 == NULL || plan == NULL || image_bytes == 0)
		return EINVAL;
	if (*raw != NULL || *prepared != NULL)
		return EBUSY;
	error = cixvpu_fw_plan_slot(plan, CIXVPU_FW_SLOT_Y, &y);
	if (error == 0)
		error = cixvpu_fw_plan_slot(plan, CIXVPU_FW_SLOT_UV, &uv);
	if (error != 0)
		return error;
	if (y.bytes == 0 || uv.bytes == 0 || (uint64_t)y.bytes + uv.bytes != bytes)
		return EINVAL;

	const struct cixvpu_frame_source source = {
		.y = nv12, .uv = (const uint8_t *)nv12 + y.bytes,
		.y_bytes = y.bytes, .uv_bytes = uv.bytes
	};
	error = cixvpu_dma_alloc(tag32, tag64, plan, raw);
	if (error != 0)
		return error;
	error = cixvpu_prepare_frame_slots_cpu(raw, plan, image, image_bytes,
	    pin, &source, prepared);
	if (error != 0) {
		cleanup = cixvpu_dma_free(raw);
		return cleanup != 0 ? cleanup : error;
	}
	error = cixvpu_prepared_sync_initial(*prepared);
	if (error != 0) {
		cleanup = cixvpu_prepared_free(prepared);
		return cleanup != 0 ? cleanup : error;
	}
	return 0;
}

int
cixvpu_frame_identity(uint64_t *sequence, struct cixvpu_queue_identity *id)
{
	if (sequence == NULL || id == NULL)
		return EINVAL;
	if (*sequence > UINT64_MAX - 3)
		return EOVERFLOW;
	id->frame_handle = ++*sequence;
	id->output_handle = ++*sequence;
	id->input_tag = ++*sequence;
	return 0;
}

int
cixvpu_frame_tag(uint64_t *sequence, uint64_t *tag)
{
	if (sequence == NULL || tag == NULL)
		return EINVAL;
	if (*sequence == UINT64_MAX)
		return EOVERFLOW;
	*tag = ++*sequence;
	return 0;
}

int
cixvpu_frame_pump_open(struct cixvpu_frame_pump *s, struct cixvpu_prepared *owner,
    const struct cixvpu_queue_identity *id, int (*notify)(void *), void *cookie)
{
	if (s == NULL || notify == NULL)
		return EINVAL;
	if (s->owner != NULL)
		return EBUSY;
	int error = cixvpu_prepared_queue_open_stream(owner, id);
	if (error == 0) {
		s->owner = owner;
		s->notify = notify;
		s->cookie = cookie;
	}
	return error;
}

static void
pump_begin(struct cixvpu_frame_pump *s, void *coded, size_t capacity)
{
	s->coded = coded;
	s->capacity = capacity;
	s->filled = 0;
	s->started = s->active = true;
	s->send_input = s->send_output = true;
	s->read_input = s->read_output = false;
	s->input_done = s->output_end = s->keyframe = s->picture = false;
}

int
cixvpu_frame_pump_first(struct cixvpu_frame_pump *s, void *coded, size_t capacity)
{
	if (s == NULL || s->owner == NULL || coded == NULL || capacity == 0)
		return EINVAL;
	if (s->error != 0)
		return s->error;
	if (s->started)
		return EBUSY;
	pump_begin(s, coded, capacity);
	return 0;
}

int
cixvpu_frame_pump_next(struct cixvpu_frame_pump *s, const void *pixels, size_t bytes,
    uint64_t tag, bool idr, void *coded, size_t capacity)
{
	if (s == NULL || s->owner == NULL || coded == NULL || capacity == 0)
		return EINVAL;
	if (s->error != 0)
		return s->error;
	if (s->active || !s->started)
		return EBUSY;
	int error = cixvpu_prepared_queue_next_frame(s->owner, pixels, bytes, tag, idr, false);
	if (error == 0)
		pump_begin(s, coded, capacity);
	return error;
}

static int
pump_notify(struct cixvpu_frame_pump *s)
{
	int error = s->notify(s->cookie);
	/* Publication has happened, so no transient result may replay it. */
	return error == EAGAIN ? EIO : error;
}

static void
pump_complete(struct cixvpu_frame_pump *s, struct cixvpu_pump_result *r)
{
	r->kind = CIX_PUMP_COMPLETE;
	r->bytes = s->filled;
	r->keyframe = s->keyframe;
	s->active = false;
	s->coded = NULL;
}

/*
 * CIX can mark a whole access unit CODECCONFIG when it prefixes the first
 * picture with VPS/SPS/PPS. In Annex B a VCL NAL has type 0..31, a clear
 * forbidden bit and nonzero temporal_id_plus1. Look in the assembled bytes
 * so the start code, header or first payload byte may span two returns.
 */
static bool
pump_has_picture(const uint8_t *data, size_t bytes)
{
	if (bytes < 6)
		return false;
	for (size_t i = 2; i < bytes - 3; i++) {
		if (data[i] == 1 && data[i - 1] == 0 && data[i - 2] == 0 &&
		    data[i + 1] < 0x40 && (data[i + 2] & 7) != 0)
			return true;
	}
	return false;
}

static int
pump_once(struct cixvpu_frame_pump *s, struct cixvpu_pump_result *r)
{
	enum cixvpu_boot_rpc_result rpc;
	int error;

	if (!s->active) {
		r->kind = CIX_PUMP_WAIT;
		return 0;
	}
	if (s->input_done && s->output_end) {
		pump_complete(s, r);
		return 0;
	}
	error = cixvpu_prepared_boot_rpc_step(s->owner, &rpc);
	if (error != 0)
		return error;
	if (rpc != CIXVPU_BOOT_RPC_IDLE && rpc != CIXVPU_BOOT_RPC_PENDING)
		return pump_notify(s);
	if (s->read_input) {
		struct cixvpu_buffer_frame_result input;
		error = cixvpu_prepared_queue_input_return(s->owner, &input);
		if (error)
			return error;
		if (input.rejected || input.corrupt)
			return EIO;
		s->read_input = false;
		s->input_done = true;
		r->kind = CIX_PUMP_INPUT_RETURN;
		return 0;
	}
	if (s->read_output) {
		struct cixvpu_buffer_bitstream_result out;
		size_t remaining = s->capacity - s->filled;
		void *next = remaining ? s->coded + s->filled : NULL;
		error = cixvpu_prepared_queue_output_copy(s->owner, next, remaining, &out);
		if (error)
			return error;
		/* FRAME input has EOS clear; returned EOS terminates this stream. */
		if (out.flags & STREAM_EOS)
			return EPROTO;
		if (out.flags & STREAM_ENC_STATS)
			return ENOTSUP;
		s->read_output = false;
		s->filled += out.filled;
		if (out.filled != 0) {
			s->picture |= (out.flags & STREAM_CONFIG) == 0;
			s->keyframe |= (out.flags & STREAM_SYNC) != 0;
		}
		s->output_end = (out.flags & (STREAM_FRAME_END | STREAM_BSEOF)) != 0;
		if (s->output_end && !s->picture && !pump_has_picture(s->coded, s->filled))
			return EPROTO;
		s->send_output = !s->output_end;
		if (s->output_end && s->input_done)
			pump_complete(s, r);
		return 0;
	}
	if (s->send_output || s->send_input) {
		bool output = s->send_output;
		error = cixvpu_prepared_queue_submit(s->owner,
		    output ? CIXVPU_Q_OUTPUT_EMPTY : CIXVPU_Q_INPUT_ONCE);
		if (error == 0) {
			if (output)
				s->send_output = false;
			else
				s->send_input = false;
			return pump_notify(s);
		}
		if (error != EAGAIN)
			return error;
		/* A full transmit ring must not starve available receive credits. */
	}
	error = cixvpu_prepared_queue_receive(s->owner, &r->event);
	if (error != 0)
		return error;
	switch (r->event.kind) {
	case CIXVPU_Q_INPUT_AVAILABLE:
		s->read_input = true;
		break;
	case CIXVPU_Q_OUTPUT_AVAILABLE:
		s->read_output = true;
		break;
	default:
		r->kind = CIX_PUMP_EVENT;
		break;
	}
	return 0;
}

int
cixvpu_frame_pump_step(struct cixvpu_frame_pump *s, struct cixvpu_pump_result *out)
{
	if (s == NULL || s->owner == NULL || out == NULL)
		return EINVAL;
	if (s->error != 0)
		return s->error;
	struct cixvpu_pump_result r = { .kind = CIX_PUMP_PROGRESS };
	int error = pump_once(s, &r);
	if (error == EAGAIN) {
		r.kind = CIX_PUMP_WAIT;
	} else if (error != 0) {
		s->error = error;
		(void)cixvpu_prepared_queue_hold(s->owner, error);
		return error;
	}
	*out = r;
	return 0;
}
