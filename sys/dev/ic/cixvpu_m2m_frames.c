/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/errno.h>
#include <dev/ic/cixvpu_m2m_frames.h>

static int
frame_settings(const struct cixvpu_m2m_submission *r, size_t capacity,
    struct cixvpu_stream_settings *settings)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	if (r->job.drain || r->fps_q16 == 0 || r->bitrate == 0 || r->gop_size == 0 ||
	    cixvpu_m2m_getfmt(&r->layout, &f) != 0 || r->input_size != f.fmt.pix.sizeimage ||
	    r->capture_size != r->layout.bitstream || r->capture_size > capacity)
		return EINVAL;
	settings->fps_q16 = r->fps_q16;
	settings->bitrate = r->bitrate;
	settings->gop = r->gop_size;
	switch (r->hevc_level) {
	case V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1:
		settings->level = CIXVPU_COMMAND_HEVC_LEVEL_41;
		break;
	case V4L2_MPEG_VIDEO_HEVC_LEVEL_5:
		settings->level = CIXVPU_COMMAND_HEVC_LEVEL_5;
		break;
	default:
		return EOPNOTSUPP;
	}
	return 0;
}

static void
accept(struct cixvpu_m2m_frames *s, const struct cixvpu_m2m_submission *r, void *coded)
{
	s->request = *r;
	s->coded = coded;
	s->active = true;
	s->input_returned = false;
}

int
cixvpu_m2m_frames_begin(struct cixvpu_m2m_frames *s, struct cixvpu_m2m_file *file,
    const struct cixvpu_m2m_submission *r, struct cixvpu_prepared *prepared,
    const struct cixvpu_queue_identity *id, int (*notify)(void *), void *cookie,
    void *coded, size_t capacity)
{
	struct cixvpu_stream_settings settings;
	if (s == NULL || file == NULL || r == NULL || coded == NULL)
		return EINVAL;
	if (s->file != NULL)
		return EBUSY;
	int error = frame_settings(r, capacity, &settings);
	if (error == 0)
		error = cixvpu_frame_pump_open(&s->pump, prepared, id, notify, cookie);
	if (error == 0)
		error = cixvpu_frame_pump_configure(&s->pump, &settings);
	if (error == 0) {
		s->file = file;
		accept(s, r, coded);
	}
	return error;
}

int
cixvpu_m2m_frames_next(struct cixvpu_m2m_frames *s,
    const struct cixvpu_m2m_submission *r, void *pixels, size_t bytes, uint64_t tag,
    void *coded, size_t capacity)
{
	struct cixvpu_stream_settings settings;
	if (s == NULL || s->file == NULL || r == NULL || pixels == NULL || coded == NULL ||
	    tag == 0 || bytes != r->input_size)
		return EINVAL;
	if (s->error != 0)
		return s->error;
	if (s->active)
		return EBUSY;
	int error = frame_settings(r, capacity, &settings);
	if (error != 0)
		return error;
	const struct cixvpu_m2m_submission *prior = &s->request;
	/* Midstream option changes need their own firmware acknowledgements. */
	if (prior->layout.width != r->layout.width || prior->layout.height != r->layout.height ||
	    prior->layout.stride != r->layout.stride || prior->layout.bitstream != r->layout.bitstream ||
	    prior->fps_q16 != r->fps_q16 || prior->bitrate != r->bitrate ||
	    prior->gop_size != r->gop_size || prior->hevc_level != r->hevc_level)
		return EOPNOTSUPP;
	error = cixvpu_m2m_front_read(s->file, &r->job.output, pixels, bytes);
	if (error == 0)
		error = cixvpu_frame_pump_next(&s->pump, pixels, bytes, tag, r->force_idr,
		    coded, r->capture_size);
	if (error == 0)
		accept(s, r, coded);
	return error;
}

int
cixvpu_m2m_frames_step(struct cixvpu_m2m_frames *s, struct cixvpu_pump_result *event)
{
	if (s == NULL || event == NULL || s->file == NULL)
		return EINVAL;
	if (s->error != 0)
		return s->error;
	if (!s->active)
		return EAGAIN;
	int error = cixvpu_frame_pump_step(&s->pump, event);
	if (error == 0) {
		const struct cixvpu_m2m_job *job = &s->request.job;
		switch (event->kind) {
		case CIX_PUMP_CONFIGURED:
			error = cixvpu_frame_pump_first(&s->pump, s->coded, s->request.capture_size);
			break;
		case CIX_PUMP_INPUT_RETURN:
			if (s->input_returned)
				error = EPROTO;
			else
				error = cixvpu_m2m_front_output(s->file, &job->output, false);
			if (error == 0)
				s->input_returned = true;
			break;
		case CIX_PUMP_COMPLETE:
			if (!s->input_returned || event->bytes == 0 ||
			    event->bytes > s->request.capture_size) {
				error = EPROTO;
				break;
			}
			error = cixvpu_hevc_repeat_headers(&s->headers, s->coded,
			    s->request.capture_size, &event->bytes);
			if (error != 0)
				break;
			/* Nonsync alone does not identify the slice type. */
			error = cixvpu_m2m_front_capture(s->file, &job->capture, s->coded,
			    (uint32_t)event->bytes, event->keyframe ? V4L2_BUF_FLAG_KEYFRAME : 0);
			s->active = false;
			break;
		default:
			break;
		}
	}
	if (error != 0)
		s->error = error;
	return error;
}
