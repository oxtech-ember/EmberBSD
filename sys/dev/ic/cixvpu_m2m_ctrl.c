/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/kmem.h>
#include <sys/systm.h>
#include <dev/ic/cixvpu_m2m_ctrl.h>

#define DEFAULT_RATE 500000
#define DEFAULT_GOP 30
#define MAX_FPS 256

/* ITU-T H.265, Annex A. Main tier limits for the two encoder layouts. */
#define LEVEL41_PICTURE 2228224U
#define LEVEL41_SAMPLES_PER_S 133693440U
#define LEVEL5_SAMPLES_PER_S 267386880U
#define LEVEL41_BITRATE 20000000
#define LEVEL5_BITRATE 25000000

struct control_desc {
	uint32_t id, type;
	const char *name;
	int32_t min, max, step, def;
	uint32_t flags;
};

/* Keep ascending IDs for NEXT_CTRL enumeration. */
static const struct control_desc controls[] = {
	{V4L2_CID_MPEG_CLASS, V4L2_CTRL_TYPE_CTRL_CLASS, "Codec Controls",
	    0, 0, 0, 0, V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_WRITE_ONLY},
	{V4L2_CID_MPEG_VIDEO_B_FRAMES, V4L2_CTRL_TYPE_INTEGER, "Video B Frames",
	    0, 0, 1, 0, 0},
	{V4L2_CID_MPEG_VIDEO_GOP_SIZE, V4L2_CTRL_TYPE_INTEGER, "Video GOP Size",
	    1, INT32_MAX, 1, DEFAULT_GOP, 0},
	{V4L2_CID_MPEG_VIDEO_BITRATE, V4L2_CTRL_TYPE_INTEGER, "Video Bitrate",
	    1000, LEVEL5_BITRATE, 1, DEFAULT_RATE, 0},
	{V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, V4L2_CTRL_TYPE_BUTTON,
	    "Force Key Frame", 0, 0, 0, 0,
	    V4L2_CTRL_FLAG_WRITE_ONLY | V4L2_CTRL_FLAG_EXECUTE_ON_WRITE},
	{V4L2_CID_MPEG_VIDEO_HEVC_PROFILE, V4L2_CTRL_TYPE_MENU, "HEVC Profile",
	    0, 0, 1, V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN, 0},
	{V4L2_CID_MPEG_VIDEO_HEVC_LEVEL, V4L2_CTRL_TYPE_MENU, "HEVC Level",
	    V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1, V4L2_MPEG_VIDEO_HEVC_LEVEL_5,
	    1, V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1, 0},
};

void
cixvpu_m2m_ctrl_init(struct cixvpu_m2m_ctrl *s)
{
	*s = (struct cixvpu_m2m_ctrl){
		.period = { .numerator = 1, .denominator = 60 },
		.hevc_level = V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1,
		.requested_level = V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1,
		.fps_q16 = 60U << 16, .bitrate = DEFAULT_RATE, .gop_size = DEFAULT_GOP,
	};
}

static uint32_t
minimum_level(const struct cixvpu_m2m_ctrl *s)
{
	uint64_t samples = (uint64_t)s->luma_samples * s->period.denominator;
	if (s->luma_samples > LEVEL41_PICTURE || s->bitrate > LEVEL41_BITRATE ||
	    samples > (uint64_t)LEVEL41_SAMPLES_PER_S * s->period.numerator)
		return V4L2_MPEG_VIDEO_HEVC_LEVEL_5;
	return V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1;
}

void
cixvpu_m2m_ctrl_layout(struct cixvpu_m2m_ctrl *s, uint32_t width, uint32_t height)
{
	/* The format layer has checked width * height and the NV12 size in u32. */
	s->luma_samples = width * height;
	if ((uint64_t)s->luma_samples * s->period.denominator >
	    (uint64_t)LEVEL5_SAMPLES_PER_S * s->period.numerator) {
		s->period = (struct v4l2_fract){.numerator = s->luma_samples,
		    .denominator = LEVEL5_SAMPLES_PER_S};
		s->fps_q16 = ((uint64_t)LEVEL5_SAMPLES_PER_S << 16) / s->luma_samples;
	}
	s->hevc_level = MAX(s->requested_level, minimum_level(s));
}

uint64_t
cixvpu_m2m_idr_pending(const struct cixvpu_m2m_ctrl *s)
{
	return s->force_idr ? s->idr_generation : 0;
}

void
cixvpu_m2m_idr_submitted(struct cixvpu_m2m_ctrl *s, uint64_t token)
{
	if (token != 0 && token == s->idr_generation)
		s->force_idr = false;
}

static int
streamparm(struct cixvpu_m2m_ctrl *s, u_long cmd, struct v4l2_streamparm *p)
{
	const uint32_t type = p->type;
	if (type != V4L2_BUF_TYPE_VIDEO_OUTPUT && type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
		return EINVAL;
	if (cmd == VIDIOC_S_PARM && type == V4L2_BUF_TYPE_VIDEO_OUTPUT) {
		struct v4l2_fract t = p->parm.output.timeperframe;
		if (t.numerator != 0 && t.denominator != 0) {
			if ((uint64_t)t.numerator * MAX_FPS < t.denominator) {
				t.numerator = 1;
				t.denominator = MAX_FPS;
			}
			uint32_t rate = ((uint64_t)t.denominator << 16) / t.numerator;
			if (rate == 0 || (uint64_t)s->luma_samples * t.denominator >
			    (uint64_t)LEVEL5_SAMPLES_PER_S * t.numerator)
				return ERANGE;
			s->period = t;
			s->fps_q16 = rate;
			s->hevc_level = MAX(s->requested_level, minimum_level(s));
		}
	}
	memset(p, 0, sizeof(*p));
	p->type = type;
	if (type == V4L2_BUF_TYPE_VIDEO_OUTPUT) {
		p->parm.output.capability = V4L2_CAP_TIMEPERFRAME;
		p->parm.output.timeperframe = s->period;
	} else {
		p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
		p->parm.capture.timeperframe = s->period;
	}
	return 0;
}

static const struct control_desc *
find_control(uint32_t id, bool enumerate)
{
	const bool next = enumerate && (id & V4L2_CTRL_FLAG_NEXT_CTRL);
	if (next)
		id &= ~(V4L2_CTRL_FLAG_NEXT_CTRL | V4L2_CTRL_FLAG_NEXT_COMPOUND);
	for (unsigned i = 0; i < __arraycount(controls); i++) {
		const struct control_desc *d = &controls[i];
		if (next ? d->id > id : d->id == id)
			return d;
	}
	return NULL;
}

static int
query(u_long cmd, void *data)
{
	if (cmd == VIDIOC_QUERYMENU) {
		struct v4l2_querymenu *q = data;
		const struct control_desc *d = find_control(q->id, false);
		if (!d || d->type != V4L2_CTRL_TYPE_MENU || q->index < (uint32_t)d->min ||
		    q->index > (uint32_t)d->max)
			return EINVAL;
		const char *name = "Main";
		if (q->id == V4L2_CID_MPEG_VIDEO_HEVC_LEVEL)
			name = q->index == V4L2_MPEG_VIDEO_HEVC_LEVEL_5 ? "5" : "4.1";
		memset(q->name, 0, sizeof(q->name));
		strlcpy((char *)q->name, name, sizeof(q->name));
		q->reserved = 0;
		return 0;
	}
	if (cmd == VIDIOC_QUERY_EXT_CTRL) {
		struct v4l2_query_ext_ctrl *q = data;
		const struct control_desc *d = find_control(q->id, true);
		if (d == NULL)
			return EINVAL;
		memset(q, 0, sizeof(*q));
		q->id = d->id;
		q->type = d->type;
		strlcpy(q->name, d->name, sizeof(q->name));
		q->minimum = d->min;
		q->maximum = d->max;
		q->step = d->step;
		q->default_value = d->def;
		q->flags = d->flags;
		q->elem_size = sizeof(int32_t);
		q->elems = 1;
		return 0;
	}
	struct v4l2_queryctrl *q = data;
	const struct control_desc *d = find_control(q->id, true);
	if (d == NULL)
		return EINVAL;
	memset(q, 0, sizeof(*q));
	q->id = d->id;
	q->type = d->type;
	strlcpy((char *)q->name, d->name, sizeof(q->name));
	q->minimum = d->min;
	q->maximum = d->max;
	q->step = d->step;
	q->default_value = d->def;
	q->flags = d->flags;
	return 0;
}

static int
control_value(struct cixvpu_m2m_ctrl *s, uint32_t id, int32_t *value,
    bool get, bool defaults)
{
	const struct control_desc *d = find_control(id, false);
	if (d == NULL)
		return EINVAL;
	if (get) {
		if (d->flags & V4L2_CTRL_FLAG_WRITE_ONLY)
			return EACCES;
		*value = d->def;
		if (!defaults && id == V4L2_CID_MPEG_VIDEO_BITRATE)
			*value = s->bitrate;
		if (!defaults && id == V4L2_CID_MPEG_VIDEO_GOP_SIZE)
			*value = s->gop_size;
		if (!defaults && id == V4L2_CID_MPEG_VIDEO_HEVC_LEVEL)
			*value = (int32_t)s->hevc_level;
		return 0;
	}
	if (d->flags & V4L2_CTRL_FLAG_READ_ONLY)
		return EACCES;
	if (d->type == V4L2_CTRL_TYPE_BUTTON) {
		if (s->idr_generation == UINT64_MAX)
			return EOVERFLOW;
		s->idr_generation++;
		s->force_idr = true;
		return 0;
	}
	if (*value < d->min || *value > d->max)
		return ERANGE;
	if (id == V4L2_CID_MPEG_VIDEO_HEVC_LEVEL)
		s->requested_level = (uint32_t)*value;
	else if (id == V4L2_CID_MPEG_VIDEO_BITRATE)
		s->bitrate = *value;
	else if (id == V4L2_CID_MPEG_VIDEO_GOP_SIZE)
		s->gop_size = *value;
	s->hevc_level = MAX(s->requested_level, minimum_level(s));
	return 0;
}

static int
extended(struct cixvpu_m2m_ctrl *s, u_long cmd, struct v4l2_ext_controls *e)
{
	const bool get = cmd == VIDIOC_G_EXT_CTRLS;
	const bool defaults = e->which == V4L2_CTRL_WHICH_DEF_VAL;
	e->error_idx = e->count;
	if (e->reserved[0] || e->reserved[1] ||
	    (e->which != V4L2_CTRL_WHICH_CUR_VAL &&
	    e->which != V4L2_CTRL_CLASS_MPEG && !(get && defaults)))
		return EINVAL;
	if (e->count == 0)
		return 0;
	/* V4L2 limits one extended-control transaction to 1024 elements. */
	if (e->count > 1024)
		return E2BIG;
	size_t size = e->count * sizeof(struct v4l2_ext_control);
	struct v4l2_ext_control *v = kmem_alloc(size, KM_SLEEP);
	struct cixvpu_m2m_ctrl next = *s;
	uint32_t level_index = e->count;
	int error = copyin(e->controls, v, size);
	if (!error) {
		for (uint32_t i = 0; i < e->count; i++) {
			int32_t value = v[i].value;
			if (v[i].size || v[i].reserved2[0])
				error = EINVAL;
			else
				error = control_value(&next, v[i].id, &value, get, defaults);
			if (error) {
				e->error_idx = i;
				break;
			}
			if (!get && v[i].id == V4L2_CID_MPEG_VIDEO_HEVC_LEVEL)
				level_index = i;
			v[i].value = value;
		}
	}
	/* A level and a bitrate in the same transaction may appear in either order. */
	if (!error && level_index != e->count && next.requested_level < minimum_level(&next)) {
		error = ERANGE;
		e->error_idx = level_index;
	}
	if (!error)
		error = copyout(v, e->controls, size);
	if (!error && cmd == VIDIOC_S_EXT_CTRLS)
		*s = next;
	kmem_free(v, size);
	return error;
}

int
cixvpu_m2m_ctrl_ioctl(struct cixvpu_m2m_ctrl *s, u_long cmd, void *data)
{
	switch (cmd) {
	case VIDIOC_G_PARM:
	case VIDIOC_S_PARM:
		return streamparm(s, cmd, data);
	case VIDIOC_QUERYCTRL:
	case VIDIOC_QUERY_EXT_CTRL:
	case VIDIOC_QUERYMENU:
		return query(cmd, data);
	case VIDIOC_G_CTRL:
	case VIDIOC_S_CTRL: {
		struct v4l2_control *c = data;
		if (cmd == VIDIOC_S_CTRL && c->id == V4L2_CID_MPEG_VIDEO_HEVC_LEVEL &&
		    c->value < (int32_t)minimum_level(s))
			return ERANGE;
		return control_value(s, c->id, &c->value, cmd == VIDIOC_G_CTRL, false);
	}
	case VIDIOC_G_EXT_CTRLS:
	case VIDIOC_S_EXT_CTRLS:
	case VIDIOC_TRY_EXT_CTRLS:
		return extended(s, cmd, data);
	default:
		return ENOTTY;
	}
}
