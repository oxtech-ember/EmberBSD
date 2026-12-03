/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/types.h>
#include <sys/videoio.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "cixvpu_m2m_format.h"

int
main(void)
{
	struct cixvpu_m2m_format selected = {128, 128, 128, 65536};
	const struct cixvpu_m2m_format sizes[] = {
		{ 128, 128, 128, 65536 }, { 2048, 1500, 2048, 262144 }
	};
	struct v4l2_format f;
	memset(&f, 0x55, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	assert(cixvpu_m2m_getfmt(&selected, &f) == 0);
	assert(f.fmt.pix.pixelformat == V4L2_PIX_FMT_NV12);
	assert(f.fmt.pix.bytesperline == 128 && f.fmt.pix.sizeimage == 24576);
	f.fmt.pix.width = 2048;
	f.fmt.pix.height = 1500;
	f.fmt.pix.bytesperline = 0;
	assert(cixvpu_m2m_tryfmt(&selected, sizes, 2, &f) == 0);
	assert(selected.width == 128);
	assert(f.fmt.pix.sizeimage == 4608000 && f.fmt.pix.bytesperline == 2048);
	assert(cixvpu_m2m_setfmt(&selected, sizes, 2, &f) == 0);
	assert(selected.width == 2048 && selected.height == 1500);
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	assert(cixvpu_m2m_getfmt(&selected, &f) == 0);
	assert(f.fmt.pix.pixelformat == V4L2_PIX_FMT_HEVC && f.fmt.pix.sizeimage == 262144);
	f.fmt.pix.width = 16;
	f.fmt.pix.height = 16;
	f.fmt.pix.sizeimage = 1;
	assert(cixvpu_m2m_setfmt(&selected, sizes, 2, &f) == 0 && selected.bitstream == 262144);
	f.fmt.pix.sizeimage = 0xffffffff;
	assert(cixvpu_m2m_setfmt(&selected, sizes, 2, &f) == 0 && selected.bitstream == 262144);
	assert(f.fmt.pix.width == 2048 && f.fmt.pix.height == 1500);
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	assert(cixvpu_m2m_getfmt(&selected, &f) == 0);
	f.fmt.pix.width = 2049;
	assert(cixvpu_m2m_setfmt(&selected, sizes, 2, &f) == 0 && selected.width == 2048);
	f.fmt.pix.width = 2048;
	f.fmt.pix.bytesperline = 4096;
	assert(cixvpu_m2m_tryfmt(&selected, sizes, 2, &f) == 0);
	assert(f.fmt.pix.bytesperline == 2048);
	f.type = V4L2_BUF_TYPE_VIDEO_OVERLAY;
	assert(cixvpu_m2m_getfmt(&selected, &f) == EINVAL);
	selected.stride = 0xffffffff;
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	assert(cixvpu_m2m_getfmt(&selected, &f) == EINVAL);
	puts("NV12/HEVC format negotiation uses firmware slot geometry");
	return 0;
}
