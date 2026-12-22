/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted. Independent expected hardware byte vectors. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int u_int;
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#include "sun60i_a733_de352.h"
#include "sun60i_a733_de352.c"

static unsigned checks;
#define CHECK(c) do { const bool ok = (c); assert(ok); checks++; } while (0)

static void
reject_rgb(struct sun60i_a733_de352_rgb in, int expected)
{
	struct sun60i_a733_de352_rgb_words out, saved;

	memset(&out, 0xa5, sizeof(out));
	saved = out;
	CHECK(sun60i_a733_de352_rgb_encode(&in, &out) == expected);
	CHECK(memcmp(&out, &saved, sizeof(out)) == 0);
}

static void
rgb(void)
{
	struct sun60i_a733_de352_rgb in = { 640, 480, 2560, 0x1234567800, 1228800 };
	struct sun60i_a733_de352_rgb_words out;

	CHECK(sun60i_a733_de352_rgb_encode(&in, &out) == 0);
	CHECK(out.attribute == 0xff000403 && out.size == 0x01df027f);
	CHECK(out.pitch == 2560 && out.address_low == 0x34567800);
	CHECK(out.address_high_byte == 0x12 && out.required_bytes == 1228800);
	CHECK(out.coordinate == 0 && out.channel_size == out.size);
	CHECK(out.bottom_low == 0 && out.bottom_high_byte == 0 && out.fill_color == 0);
	CHECK(out.coarse_horizontal == 0 && out.coarse_vertical == 0);
	in = (struct sun60i_a733_de352_rgb){ 1, 1, 4, 0, 4 };
	CHECK(sun60i_a733_de352_rgb_encode(&in, &out) == 0);
	CHECK(out.size == 0 && out.required_bytes == 4);
	/* The last padded row is owned too; a visible-pixel-only span is rejected. */
	in = (struct sun60i_a733_de352_rgb){ 3, 2, 32, 0, 64 };
	CHECK(sun60i_a733_de352_rgb_encode(&in, &out) == 0);
	CHECK(out.required_bytes == 64);
	in.mapped_bytes = 44;
	reject_rgb(in, ERANGE);
	in = (struct sun60i_a733_de352_rgb){ 8192, 8192, 32768, 0xfff0000000, 268435456 };
	CHECK(sun60i_a733_de352_rgb_encode(&in, &out) == 0);
	CHECK(out.size == 0x1fff1fff && out.address_high_byte == 255);
	CHECK(out.address_low == 0xf0000000 && out.required_bytes == 268435456);
	in.dma += 4;
	reject_rgb(in, ERANGE);
	static const struct sun60i_a733_de352_rgb bad[] = {
		{ 0, 1, 4, 0, 4 }, { 1, 0, 4, 0, 4 },
		{ 8193, 1, 32772, 0, 32772 }, { 1, 8193, 4, 0, 32772 },
		{ UINT32_MAX, 1, UINT32_MAX, 0, UINT64_MAX },
		{ 1, UINT32_MAX, 4, 0, UINT64_MAX },
		{ 1, 1, 0, 0, 4 }, { 2, 1, 4, 0, 4 }, { 1, 1, 5, 0, 5 },
		{ 1, 1, 4, 1, 4 }, { 1, 1, 4, 2, 4 }, { 1, 1, 4, 3, 4 }
	};
	for (unsigned i = 0; i < __arraycount(bad); i++)
		reject_rgb(bad[i], EINVAL);
	static const struct sun60i_a733_de352_rgb range[] = {
		{ 1, 1, 4, 0, 3 }, { 1, 1, 4, 0x10000000000, 4 },
		{ 1, 1, 4, 0xfffffffffffffffc, UINT64_MAX },
		{ 1, 8192, 0xfffffffc, 0, UINT64_MAX }
	};
	for (unsigned i = 0; i < __arraycount(range); i++)
		reject_rgb(range[i], ERANGE);
	CHECK(sun60i_a733_de352_rgb_encode(NULL, &out) == EINVAL);
	CHECK(sun60i_a733_de352_rgb_encode(&in, NULL) == EINVAL);
}

static void
reject_rcq(struct sun60i_a733_de352_rcq_block in, int expected)
{
	uint8_t out[16], saved[16];

	memset(out, 0xa5, sizeof(out));
	memcpy(saved, out, sizeof(saved));
	CHECK(sun60i_a733_de352_rcq_encode(&in, out) == expected);
	CHECK(memcmp(out, saved, sizeof(out)) == 0);
}

static void
rcq(void)
{
	struct sun60i_a733_de352_rcq_block in = { 0xab12345660, 0x1c, 0x1c10e0, true };
	uint8_t out[16];
	static const uint8_t expected[16] = {
		0x60, 0x56, 0x34, 0x12, 0x1c, 0, 0, 0xab,
		1, 0, 0, 0, 0xe0, 0x10, 0x1c, 0
	};

	CHECK(sun60i_a733_de352_rcq_encode(&in, out) == 0);
	CHECK(memcmp(out, expected, sizeof(out)) == 0);
	in.dirty = false;
	CHECK(sun60i_a733_de352_rcq_encode(&in, out) == 0);
	CHECK(out[8] == 0 && memcmp(out, expected, 8) == 0 &&
	    memcmp(out + 9, expected + 9, 7) == 0);
	in = (struct sun60i_a733_de352_rcq_block){ 0xffffffffe0, 32, 0x3fffe0, true };
	CHECK(sun60i_a733_de352_rcq_encode(&in, out) == 0);
	CHECK(out[0] == 0xe0 && out[3] == 0xff && out[7] == 0xff);
	static const struct sun60i_a733_de352_rcq_block bad[] = {
		{ 0, 0, 0, true }, { 0, 0x1000000, 0, true },
		{ 0, 1, 0, true }, { 0, 2, 0, true }, { 0, 3, 0, true },
		{ 0, 4, 1, true }, { 0, 4, 2, true }, { 0, 4, 3, true }
	};
	for (unsigned i = 0; i < __arraycount(bad); i++)
		reject_rcq(bad[i], EINVAL);
	for (unsigned i = 1; i < 32; i++)
		reject_rcq((struct sun60i_a733_de352_rcq_block){ i, 4, 0, true }, EINVAL);
	static const struct sun60i_a733_de352_rcq_block range[] = {
		{ 0x10000000000, 4, 0, true }, { 0xffffffffffffffe0, 4, 0, true },
		{ 0xffffffffe0, 36, 0, true }, { 0, 4, 0x400000, true },
		{ 0, 4, 0xfffffffc, true }, { 0, 36, 0x3fffe0, true }
	};
	for (unsigned i = 0; i < __arraycount(range); i++)
		reject_rcq(range[i], ERANGE);
	CHECK(sun60i_a733_de352_rcq_encode(NULL, out) == EINVAL);
	CHECK(sun60i_a733_de352_rcq_encode(&in, NULL) == EINVAL);
}

static void
list_size(void)
{
	uint32_t out;

	for (uint32_t i = 1; i <= 16; i++) {
		CHECK(sun60i_a733_de352_rcq_list_size(i, &out) == 0);
		CHECK(out == ((i + 1) / 2) * 32);
	}
	CHECK(sun60i_a733_de352_rcq_list_size(268435454, &out) == 0);
	CHECK(out == 4294967264U);
	out = 0xa5a5a5a5;
	CHECK(sun60i_a733_de352_rcq_list_size(0, &out) == EINVAL);
	CHECK(out == 0xa5a5a5a5);
	CHECK(sun60i_a733_de352_rcq_list_size(268435455, &out) == EOVERFLOW);
	CHECK(out == 0xa5a5a5a5);
	CHECK(sun60i_a733_de352_rcq_list_size(UINT32_MAX, &out) == EOVERFLOW);
	CHECK(out == 0xa5a5a5a5);
	CHECK(sun60i_a733_de352_rcq_list_size(1, NULL) == EINVAL);
}

/* One 1920x1080 picture with tight planes: Y, then Cb, then Cr. */
static const struct sun60i_a733_de352_rgb hd = {
	1920, 1080, 1920, 0x40000000, 3110400
};
static const struct sun60i_a733_de352_video hd_video = {
	A733_DE352_BT709, false, { 2073600, 2592000 }, { 960, 960 },
	0, 152, 1280, 720
};

static void reject_video(struct sun60i_a733_de352_rgb,
    struct sun60i_a733_de352_video, int);

static void
video_words(void)
{
	static const struct { unsigned word; uint32_t value; } expected[] = {
		/* Blender pipe: enable, black, size, position, then route. */
		{ 7, 0x100 }, { 8, 0xff000000 }, { 9, 0x02cf04ff },
		{ 10, 0x00980000 }, { 11, 1 },
		/* VCH1 layer: attribute, size, pitches, addresses, window. */
		{ 12, 0xff000a03 }, { 13, 0x0437077f }, { 15, 1920 },
		{ 16, 960 }, { 17, 960 }, { 18, 0x40000000 },
		{ 19, 0x401fa400 }, { 20, 0x40278d00 }, { 30, 0x0437077f },
		/* CSC: enable, offsets, BT.709 rows, alpha. */
		{ 36, 1 }, { 37, 64 }, { 38, 512 }, { 39, 512 },
		{ 40, 0x2542a }, { 42, 0x395e2 },
		{ 44, 0x2542a }, { 45, 0xf92d1 }, { 46, 0xeef27 },
		{ 48, 0x2542a }, { 49, 0x4398d }, { 52, 0xff },
		/* Scaler enable, mode, output size and alpha. */
		{ 53, 1 }, { 54, 1 }, { 55, 0x02cf04ff }, { 56, 0xff },
		/* Luma size, steps of 1.5 and phases of 0.25. */
		{ 57, 0x0437077f }, { 59, 0x180000 }, { 60, 0x180000 },
		{ 61, 0x40000 }, { 63, 0x40000 },
		/* Chroma: steps of 0.75, phases 0.125 and -0.125. */
		{ 64, 0x021b03bf }, { 66, 0xc0000 }, { 67, 0xc0000 },
		{ 68, 0x20000 }, { 70, 0xfe0000 }
	};
	static const struct sun60i_a733_de352_block blocks[] = {
		{ 0x1c1000, 7 }, { 0x281000, 4 }, { 0x281080, 1 },
		{ 0x121000, 12 }, { 0x1210d0, 12 }, { 0x120800, 17 },
		{ 0x124000, 1 }, { 0x124010, 1 }, { 0x124040, 2 },
		{ 0x124080, 7 }, { 0x1240c0, 7 },
		{ 0x124200, 32 }, { 0x124400, 32 }, { 0x124600, 32 }
	};
	uint32_t words[167], want[71] = { 0 };

	CHECK(A733_DE352_WORDS == 167 && A733_DE352_BLOCKS == 14);
	CHECK(A733_DE352_LIST_BYTES == 224);
	CHECK(memcmp(sun60i_a733_de352_blocks, blocks, sizeof(blocks)) == 0);
	for (unsigned i = 0; i < __arraycount(expected); i++)
		want[expected[i].word] = expected[i].value;
	CHECK(sun60i_a733_de352_video_list(&hd, &hd_video, words) == 0);
	for (unsigned i = 0; i < __arraycount(want); i++)
		CHECK(words[i] == want[i]);
	/* Phase 0: a 1.5:1 tent for luma across, linear for the others. */
	CHECK(words[71] == 0x000d260d && words[103] == 0x00004000 &&
	    words[135] == 0x00004000);

	/* An RGB list disables the layer, CSC and scaler of VCH1. */
	const struct sun60i_a733_de352_rgb_words layer = {
		.attribute = 0xff000403
	};
	sun60i_a733_de352_rgb_list(&layer, 1920, 1080, words);
	CHECK(words[0] == 0xff000403 && words[7] == 0x100 && words[11] == 3);
	for (unsigned i = 12; i < __arraycount(words); i++)
		CHECK(words[i] == 0);
}

/* NV12 differs from the planar list only in the source planes. */
static void
video_nv12(void)
{
	struct sun60i_a733_de352_video v = hd_video;
	uint32_t words[167], want[167];

	v.pairs = true;
	v.pitch[0] = 1920;
	/* Element one is not used. */
	v.pitch[1] = 964;
	v.offset[1] = 8;
	CHECK(sun60i_a733_de352_video_list(&hd, &hd_video, want) == 0);
	want[12] = 0xff000803;
	want[16] = 1920;
	want[17] = 0;
	want[19] = 0x401fa400;
	want[20] = 0;
	CHECK(sun60i_a733_de352_video_list(&hd, &v, words) == 0);
	CHECK(memcmp(words, want, sizeof(words)) == 0);
	CHECK(sun60i_a733_de352_video_bytes(1920, 1080, 1920, &v) == 3110400);
	/* The chroma pitch is at least the width. */
	v.pitch[0] = 1912;
	reject_video(hd, v, EINVAL);
	CHECK(sun60i_a733_de352_video_bytes(1920, 1080, 1920, &v) == 0);
}

static void
video_filter(void)
{
	static const struct { uint32_t width, height, out_w, out_h; } scale[] = {
		{ 640, 480, 640, 480 }, { 960, 720, 640, 480 },
		{ 1280, 960, 640, 480 }, { 640, 480, 1280, 960 }
	};
	uint32_t words[167];

	for (unsigned i = 0; i < __arraycount(scale); i++) {
		const uint32_t w = scale[i].width, h = scale[i].height;
		const struct sun60i_a733_de352_rgb in = {
			w, h, w, 0, w * h * 3 / 2
		};
		const struct sun60i_a733_de352_video v = {
			A733_DE352_BT601, false, { w * h, w * h * 5 / 4 },
			{ w / 2, w / 2 }, 0, 0, scale[i].out_w, scale[i].out_h
		};

		CHECK(sun60i_a733_de352_video_list(&in, &v, words) == 0);
		for (unsigned word = 71; word < 167; word++) {
			unsigned sum = 0;

			for (unsigned tap = 0; tap < 4; tap++) {
				const unsigned weight =
				    (words[word] >> (8 * tap)) & 0xff;
				CHECK(weight <= 64);
				sum += weight;
			}
			CHECK(sum == 64);
		}
		if (i == 0)
			CHECK(words[71] == 0x00004000 &&
			    words[103] == 0x00004000 &&
			    words[135] == 0x00004000 &&
			    words[87] == 0x00202000);
	}
}

static void
reject_video(struct sun60i_a733_de352_rgb in,
    struct sun60i_a733_de352_video v, int expected)
{
	uint32_t words[167], saved[167];

	memset(words, 0xa5, sizeof(words));
	memcpy(saved, words, sizeof(saved));
	CHECK(sun60i_a733_de352_video_list(&in, &v, words) == expected);
	CHECK(memcmp(words, saved, sizeof(words)) == 0);
}

static void
video_rejections(void)
{
	struct sun60i_a733_de352_rgb in;
	struct sun60i_a733_de352_video v;

#define BAD(change, error) do { in = hd; v = hd_video; change; \
	reject_video(in, v, error); } while (0)
	BAD(in.width = 1919, EINVAL);
	BAD(in.height = 1079, EINVAL);
	BAD(in.pitch = 1928, EINVAL);
	BAD(in.pitch = 1904, EINVAL);
	BAD(v.pitch[0] = 952, EINVAL);
	BAD(v.pitch[1] = 964, EINVAL);
	BAD(v.offset[0] += 8, EINVAL);
	BAD(v.offset[1] += 8, EINVAL);
	BAD(in.dma += 8, EINVAL);
	BAD(v.width = 959, EINVAL);
	BAD(v.height = 539, EINVAL);
	BAD(v.matrix = A733_DE352_RGB, EINVAL);
	BAD(in.mapped_bytes--, ERANGE);
	BAD(in.dma = UINT64_C(0x100000000), ERANGE);
	BAD(in.dma = 0xfffffff0, ERANGE);
#undef BAD
	/* Exactly one half is the largest reduction. */
	uint32_t words[167];
	v = hd_video;
	v.width = 960;
	v.height = 540;
	CHECK(sun60i_a733_de352_video_list(&hd, &v, words) == 0);
	CHECK(sun60i_a733_de352_video_bytes(1920, 1080, 1920, &hd_video) ==
	    3110400);
	CHECK(sun60i_a733_de352_video_rate_ok(1920, 1080, 720, 148500000, 2200));
	CHECK(!sun60i_a733_de352_video_rate_ok(1920, 1080, 540, 594000000, 4400));
}

int
main(void)
{
	rgb();
	rcq();
	list_size();
	video_words();
	video_nv12();
	video_filter();
	video_rejections();
	printf("PASS: DE3.52 RGB/RCQ format: %u checks; no hardware access\n", checks);
	return 0;
}
