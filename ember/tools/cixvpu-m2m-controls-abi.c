/* SPDX-License-Identifier: BSD-2-Clause */
/* Native regression for an EmberBSD M2M encoder advertising these controls. */
#include <sys/ioctl.h>
#include <sys/videoio.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void
read_scalar(int fd, uint32_t id, int expected)
{
	struct v4l2_control c = { .id = id };
	assert(ioctl(fd, VIDIOC_G_CTRL, &c) == 0 && c.value == expected);
}

int
main(int argc, char **argv)
{
	assert(argc == 2);
	int a = open(argv[1], O_RDWR), b = open(argv[1], O_RDWR);
	assert(a >= 0 && b >= 0);
	const uint32_t rate = V4L2_CID_MPEG_VIDEO_BITRATE, gop = V4L2_CID_MPEG_VIDEO_GOP_SIZE;
	const uint32_t profile = V4L2_CID_MPEG_VIDEO_HEVC_PROFILE;
	const uint32_t level = V4L2_CID_MPEG_VIDEO_HEVC_LEVEL;
	read_scalar(a,profile,V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN);
	read_scalar(a,level,V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1);
	struct v4l2_querymenu menu = {.id = level, .index = V4L2_MPEG_VIDEO_HEVC_LEVEL_5};
	assert(ioctl(a,VIDIOC_QUERYMENU,&menu)==0 && strcmp((char *)menu.name, "5")==0);
	menu.index = V4L2_MPEG_VIDEO_HEVC_LEVEL_6;
	assert(ioctl(a,VIDIOC_QUERYMENU,&menu)<0 && errno==EINVAL);
	struct v4l2_control choice = {.id=level,.value=V4L2_MPEG_VIDEO_HEVC_LEVEL_5};
	assert(ioctl(a,VIDIOC_S_CTRL,&choice)==0);
	read_scalar(a,level,V4L2_MPEG_VIDEO_HEVC_LEVEL_5);
	read_scalar(b,level,V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1);
	const uint32_t force = V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME;
	struct v4l2_queryctrl q = { .id = V4L2_CTRL_FLAG_NEXT_CTRL };
	unsigned count = 0;
	while (ioctl(a, VIDIOC_QUERYCTRL, &q) == 0) {
		assert(++count < 32);
		q.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
	}
	assert(errno == EINVAL && count >= 3);
	struct v4l2_query_ext_ctrl qe = { .id = rate };
	assert(ioctl(a, VIDIOC_QUERY_EXT_CTRL, &qe) == 0 && qe.id == rate &&
	    qe.minimum == 1000 && qe.maximum == 25000000 && qe.default_value == 500000);
	struct v4l2_streamparm parm = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT };
	parm.parm.output.timeperframe.numerator = 1001;
	parm.parm.output.timeperframe.denominator = 30000;
	assert(ioctl(a, VIDIOC_S_PARM, &parm) == 0);
	assert(parm.parm.output.timeperframe.numerator == 1001 && parm.parm.output.timeperframe.denominator == 30000);
	parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	assert(ioctl(a, VIDIOC_G_PARM, &parm) == 0 &&
	    (parm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME) &&
	    parm.parm.capture.timeperframe.denominator == 30000);
	parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	parm.parm.output.timeperframe.numerator = 1;
	parm.parm.output.timeperframe.denominator = 9;
	assert(ioctl(a, VIDIOC_S_PARM, &parm) == 0);
	assert(ioctl(b, VIDIOC_G_PARM, &parm) == 0 && parm.parm.output.timeperframe.denominator == 60);
	struct v4l2_ext_control values[] = {{ .id=rate,.value=4000000 },{ .id=gop,.value=9 }};
	struct v4l2_ext_controls ext = {.ctrl_class=V4L2_CTRL_CLASS_MPEG, .count=2,.controls=values};
	/* Interdependent controls validate against the complete requested set. */
	struct v4l2_ext_control workload[] = {{.id=level,.value=V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1},
	    {.id=rate,.value=25000000}};
	struct v4l2_ext_controls pair = {.count=2,.controls=workload};
	assert(ioctl(a,VIDIOC_S_EXT_CTRLS,&pair)<0 && errno==ERANGE);
	read_scalar(a,rate,500000);
	workload[0]=(struct v4l2_ext_control){.id=rate,.value=25000000};
	workload[1]=(struct v4l2_ext_control){.id=level,.value=V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1};
	assert(ioctl(a,VIDIOC_TRY_EXT_CTRLS,&pair)<0 && errno==ERANGE);
	read_scalar(a,rate,500000);
	assert(ioctl(a, VIDIOC_TRY_EXT_CTRLS, &ext) == 0);
	read_scalar(a,rate,500000);
	assert(ioctl(a, VIDIOC_S_EXT_CTRLS, &ext) == 0);
	read_scalar(a,rate,4000000);
	read_scalar(a,gop,9);
	read_scalar(b,rate,500000);
	values[0].value=7000000;
	values[1].value=0;
	assert(ioctl(a, VIDIOC_S_EXT_CTRLS, &ext) < 0 && errno == ERANGE);
	read_scalar(a,rate,4000000);
	values[0].value=values[1].value=0;
	assert(ioctl(a, VIDIOC_G_EXT_CTRLS, &ext) == 0 && values[0].value==4000000 && values[1].value==9);
	ext.which=V4L2_CTRL_WHICH_DEF_VAL;
	assert(ioctl(a, VIDIOC_G_EXT_CTRLS, &ext) == 0 && values[0].value==500000 && values[1].value==30);
	struct v4l2_control c = {.id=V4L2_CID_MPEG_VIDEO_B_FRAMES,.value=0};
	assert(ioctl(a,VIDIOC_S_CTRL,&c)==0);
	c.id=force; c.value=1;
	assert(ioctl(a,VIDIOC_S_CTRL,&c)==0);
	assert(ioctl(a,VIDIOC_G_CTRL,&c)<0 && errno==EACCES);
	values[0]=(struct v4l2_ext_control){.id=force,.value=0};
	ext.which=0; ext.count=1;
	assert(ioctl(a,VIDIOC_S_EXT_CTRLS,&ext)==0);
	ext.controls=NULL;
	assert(ioctl(a,VIDIOC_G_EXT_CTRLS,&ext)<0 && errno==EFAULT);
	assert(close(a)==0 && close(b)==0);
	puts("PASS: native CIX controls, legacy and extended ABI, atomic sets, separate files and fps");
	return 0;
}
