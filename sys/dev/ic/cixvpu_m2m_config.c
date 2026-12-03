/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <dev/ic/cixvpu_m2m_config.h>

int
cixvpu_m2m_config_init(struct cixvpu_m2m_config *cfg, uint64_t session,
    const struct cixvpu_m2m_format *layouts, size_t n)
{
	struct v4l2_format format = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	if (session == 0 || session > UINT64_MAX / 2 || layouts == NULL || n == 0)
		return EINVAL;
	for (size_t i = 0; i < n; i++) {
		if (cixvpu_m2m_getfmt(&layouts[i], &format))
			return EINVAL;
	}
	memset(cfg, 0, sizeof(*cfg));
	cfg->session = session;
	cfg->layouts = layouts;
	cfg->layout_count = n;
	cfg->format = layouts[0];
	return 0;
}

static int
cixvpu_m2m_enum_format(struct v4l2_fmtdesc *desc)
{
	const uint32_t type = desc->type;
	if (desc->index != 0 ||
	    (type != V4L2_BUF_TYPE_VIDEO_OUTPUT && type != V4L2_BUF_TYPE_VIDEO_CAPTURE))
		return EINVAL;
	memset(desc, 0, sizeof(*desc));
	desc->type = type;
	if (type == V4L2_BUF_TYPE_VIDEO_OUTPUT) {
		desc->pixelformat = V4L2_PIX_FMT_NV12;
		strlcpy((char *)desc->description, "NV12", sizeof(desc->description));
	} else {
		desc->pixelformat = V4L2_PIX_FMT_HEVC;
		desc->flags = V4L2_FMT_FLAG_COMPRESSED;
		strlcpy((char *)desc->description, "HEVC", sizeof(desc->description));
	}
	return 0;
}

int
cixvpu_m2m_config_ioctl(struct cixvpu_m2m_config *cfg, u_long cmd, void *data)
{
	switch (cmd) {
	case VIDIOC_ENUM_FMT:
		return cixvpu_m2m_enum_format(data);
	case VIDIOC_ENUM_FRAMESIZES: {
		struct v4l2_frmsizeenum *size = data;
		if ((size->pixel_format != V4L2_PIX_FMT_NV12 &&
		    size->pixel_format != V4L2_PIX_FMT_HEVC) || size->index >= cfg->layout_count)
			return EINVAL;
		const struct cixvpu_m2m_format *layout = &cfg->layouts[size->index];
		size->type = V4L2_FRMSIZE_TYPE_DISCRETE;
		memset(&size->stepwise, 0, sizeof(size->stepwise));
		size->discrete.width = layout->width;
		size->discrete.height = layout->height;
		memset(size->reserved, 0, sizeof(size->reserved));
		return 0;
	}
	case VIDIOC_G_FMT:
		return cixvpu_m2m_getfmt(&cfg->format, data);
	case VIDIOC_TRY_FMT:
		return cixvpu_m2m_tryfmt(&cfg->format, cfg->layouts, cfg->layout_count, data);
	case VIDIOC_S_FMT:
		if (cfg->mem.output.queue.count != 0 || cfg->mem.capture.queue.count != 0)
			return EBUSY;
		return cixvpu_m2m_setfmt(&cfg->format, cfg->layouts, cfg->layout_count, data);
	case VIDIOC_REQBUFS: {
		struct v4l2_requestbuffers *req = data;
		struct v4l2_format format = { .type = req->type };
		int error = cixvpu_m2m_getfmt(&cfg->format, &format);
		if (error)
			return error;
		uint64_t owner = (cfg->session << 1) | (req->type == V4L2_BUF_TYPE_VIDEO_CAPTURE);
		return cixvpu_m2m_reqbufs(&cfg->mem, req, owner, format.fmt.pix.sizeimage);
	}
	case VIDIOC_QUERYBUF:
		return cixvpu_m2m_querybuf(&cfg->mem, data);
	default:
		return ENOTTY;
	}
}
