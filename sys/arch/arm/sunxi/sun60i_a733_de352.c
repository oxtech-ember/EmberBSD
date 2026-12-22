/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD, AI-assisted. Original register-data serialization.
 * Hardware facts: pinned BSP 2ac08e8c7cdc28abbdc5c9a9dd812f887ae9c79f.
 * No GPL implementation is copied.
 * See sys/arch/arm/sunxi/docs/a733-de352-format.md.
 */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <arm/sunxi/sun60i_a733_de352.h>

int
sun60i_a733_de352_rgb_encode(const struct sun60i_a733_de352_rgb *in,
    struct sun60i_a733_de352_rgb_words *out)
{
	const uint64_t limit = UINT64_C(1) << 40;
	struct sun60i_a733_de352_rgb_words words = { 0 };
	uint64_t row, needed;

	if (in == NULL || out == NULL)
		return EINVAL;
	if (in->width == 0 || in->width > 8192 ||
	    in->height == 0 || in->height > 8192)
		return EINVAL;
	row = (uint64_t)in->width * 4;
	if (in->pitch < row || (in->pitch & 3) != 0 || (in->dma & 3) != 0)
		return EINVAL;
	/* Bounded width/height and 32-bit pitch cannot overflow this product. */
	needed = (uint64_t)in->height * in->pitch;
	if (needed > in->mapped_bytes || in->dma >= limit ||
	    needed > limit - in->dma)
		return ERANGE;
	/* XRGB8888, opaque global alpha, straight RGB, progressive layer zero. */
	words.attribute = UINT32_C(0xff000403);
	words.size = (in->width - 1) | ((in->height - 1) << 16);
	words.pitch = in->pitch;
	words.address_low = (uint32_t)in->dma;
	words.address_high_byte = (uint32_t)(in->dma >> 32);
	words.channel_size = words.size;
	words.required_bytes = needed;
	*out = words;
	return 0;
}

const struct sun60i_a733_de352_block
sun60i_a733_de352_blocks[A733_DE352_BLOCKS] = {
	{ 0x1c1000, 7 }, { 0x281000, 4 }, { 0x281080, 1 },
	{ 0x121000, 12 }, { 0x1210d0, 12 }, { 0x120800, 17 },
	{ 0x124000, 1 }, { 0x124010, 1 }, { 0x124040, 2 },
	{ 0x124080, 7 }, { 0x1240c0, 7 },
	{ 0x124200, 32 }, { 0x124400, 32 }, { 0x124600, 32 }
};

void
sun60i_a733_de352_rgb_list(const struct sun60i_a733_de352_rgb_words *layer,
    uint32_t width, uint32_t height, uint32_t words[A733_DE352_WORDS])
{
	uint32_t * const rgb = &words[A733_DE352_W_RGB];
	uint32_t * const pipe = &words[A733_DE352_W_PIPE];

	memset(words, 0, sizeof(words[0]) * A733_DE352_WORDS);
	if (layer != NULL) {
		rgb[0] = layer->attribute;
		rgb[1] = layer->size;
		rgb[2] = layer->coordinate;
		rgb[3] = layer->pitch;
		rgb[4] = layer->address_low;
		rgb[5] = layer->bottom_low;
		rgb[6] = layer->fill_color;
	}
	/* Show the channel, or fill the pipe with opaque black. */
	pipe[0] = layer != NULL ? 0x100 : 0x001;
	pipe[1] = UINT32_C(0xff000000);
	pipe[2] = (width - 1) | ((height - 1) << 16);
	/* UCH0 is blender port 3. */
	words[A733_DE352_W_ROUTE] = 3;
}

uint64_t
sun60i_a733_de352_video_bytes(uint32_t width, uint32_t height, uint32_t pitch,
    const struct sun60i_a733_de352_video *v)
{
	uint64_t bytes, end;

	if (width < 16 || width > 1920 || (width & 1) != 0 ||
	    height < 16 || height > 1088 || (height & 1) != 0 ||
	    pitch < width || (pitch & 15) != 0)
		return 0;
	bytes = (uint64_t)pitch * height;
	for (u_int i = 0; i < (v->pairs ? 1 : 2); i++) {
		if (v->pitch[i] < (v->pairs ? width : width / 2) ||
		    (v->pitch[i] & 7) != 0 ||
		    (v->offset[i] & 15) != 0)
			return 0;
		end = v->offset[i] + (uint64_t)v->pitch[i] * (height / 2);
		bytes = MAX(bytes, end);
	}
	return bytes;
}

bool
sun60i_a733_de352_video_rate_ok(uint32_t width, uint32_t height,
    uint32_t out_height, uint32_t pixel_clock, uint32_t htotal)
{
	const uint64_t de_clock = 400000000;

	/* Keep 10 percent of the display engine clock in reserve. */
	return (uint64_t)width * height * (pixel_clock / 1000) * 10 <=
	    (uint64_t)htotal * out_height * (de_clock / 1000) * 9;
}

/*
 * Tent filter over the source samples. Its half width is the scale ratio,
 * at least one and at most two samples. A ratio of one is linear
 * interpolation. The four weights are signed bytes with the sum 64.
 */
static void
de352_filter(uint32_t step, bool two_taps, uint32_t out[32])
{
	const int one = 1 << 19;
	const int radius = two_taps ? one : MIN(MAX((int)step, one), 2 * one);

	for (int phase = 0; phase < 32; phase++) {
		int weight[4], sum = 0, rest = 64;
		uint32_t word = 0;

		for (int tap = 0; tap < 4; tap++) {
			int distance = (tap - 1) * one - phase * (one / 32);

			if (distance < 0)
				distance = -distance;
			weight[tap] = MAX(radius - distance, 0) / 32;
			sum += weight[tap];
		}
		for (int tap = 0; tap < 4; tap++) {
			weight[tap] = (weight[tap] * 64 + sum / 2) / sum;
			rest -= weight[tap];
		}
		/* The nearest sample takes the rounding remainder. */
		weight[phase < 16 ? 1 : 2] += rest;
		for (int tap = 0; tap < 4; tap++)
			word |= (uint32_t)weight[tap] << (8 * tap);
		out[phase] = word;
	}
}

int
sun60i_a733_de352_video_list(const struct sun60i_a733_de352_rgb *in,
    const struct sun60i_a733_de352_video *v, uint32_t words[A733_DE352_WORDS])
{
	/* Limited range to full range, 17 fractional bits, rows R, G, B. */
	static const int32_t matrix[2][3][3] = {
		{ { 152618, 0, 209194 }, { 152618, -51349, -106557 },
		    { 152618, 264403, 0 } },
		{ { 152618, 0, 234978 }, { 152618, -27951, -69849 },
		    { 152618, 276877, 0 } }
	};
	const uint32_t phase_mask = 0x00fffffe;
	uint32_t *w, hstep, vstep;
	int32_t hphase, vphase;
	uint64_t bytes;

	if (in == NULL || v == NULL || words == NULL ||
	    (v->matrix != A733_DE352_BT601 && v->matrix != A733_DE352_BT709))
		return EINVAL;
	bytes = sun60i_a733_de352_video_bytes(in->width, in->height, in->pitch, v);
	if (bytes == 0 || (in->dma & 15) != 0 ||
	    v->width < 16 || v->width > 1920 || v->height < 16 ||
	    v->height > 1080 || v->x > 1920 || v->y > 1080)
		return EINVAL;
	/* The tent filter covers a reduction to one half, or any enlargement. */
	if (in->width > 2 * v->width || in->height > 2 * v->height)
		return EINVAL;
	if (bytes > in->mapped_bytes || in->dma > UINT32_MAX ||
	    bytes - 1 > UINT32_MAX - in->dma)
		return ERANGE;

	sun60i_a733_de352_rgb_list(NULL, v->width, v->height, words);
	w = &words[A733_DE352_W_PIPE];
	w[0] = 0x100;
	w[3] = v->x | (v->y << 16);
	/* VCH1 is blender port 1. */
	words[A733_DE352_W_ROUTE] = 1;

	/* Code 8 is NV12, code 10 is planar. Opaque global alpha. */
	w = &words[A733_DE352_W_VIDEO];
	w[0] = v->pairs ? UINT32_C(0xff000803) : UINT32_C(0xff000a03);
	w[1] = (in->width - 1) | ((in->height - 1) << 16);
	w[3] = in->pitch;
	w[4] = v->pitch[0];
	w[5] = v->pairs ? 0 : v->pitch[1];
	w[6] = (uint32_t)in->dma;
	w[7] = (uint32_t)in->dma + v->offset[0];
	w[8] = v->pairs ? 0 : (uint32_t)in->dma + v->offset[1];
	words[A733_DE352_W_WINDOW + 6] = w[1];

	w = &words[A733_DE352_W_CSC];
	w[0] = 1;
	w[1] = 64;
	w[2] = w[3] = 512;
	for (u_int row = 0; row < 3; row++)
		for (u_int column = 0; column < 3; column++)
			w[4 + row * 4 + column] = 0xfffff &
			    (uint32_t)matrix[v->matrix - A733_DE352_BT601][row][column];
	w[16] = 0xff;

	/* Steps and phases have 19 fractional bits above one zero bit. */
	hstep = (in->width << 19) / v->width;
	vstep = (in->height << 19) / v->height;
	/* Align the centers of the source picture and the output picture. */
	hphase = ((int32_t)hstep - (1 << 19)) / 2;
	vphase = ((int32_t)vstep - (1 << 19)) / 2;
	words[A733_DE352_W_SCALER] = 1;
	words[A733_DE352_W_SCALER_MODE] = 1;
	words[A733_DE352_W_SCALER_OUT] =
	    (v->width - 1) | ((v->height - 1) << 16);
	words[A733_DE352_W_SCALER_OUT + 1] = 0xff;
	w = &words[A733_DE352_W_LUMA];
	w[0] = (in->width - 1) | ((in->height - 1) << 16);
	w[2] = hstep << 1;
	w[3] = vstep << 1;
	w[4] = ((uint32_t)hphase << 1) & phase_mask;
	w[6] = ((uint32_t)vphase << 1) & phase_mask;
	/* Chroma is cosited in a line and lies between two lines. */
	w = &words[A733_DE352_W_CHROMA];
	w[0] = (in->width / 2 - 1) | ((in->height / 2 - 1) << 16);
	w[2] = (hstep / 2) << 1;
	w[3] = (vstep / 2) << 1;
	w[4] = ((uint32_t)(hphase / 2) << 1) & phase_mask;
	w[6] = ((uint32_t)(vphase / 2 - (1 << 17)) << 1) & phase_mask;
	de352_filter(hstep, false, &words[A733_DE352_W_LUMA_H]);
	de352_filter(vstep, true, &words[A733_DE352_W_LUMA_V]);
	de352_filter(hstep / 2, false, &words[A733_DE352_W_CHROMA_H]);
	return 0;
}

int
sun60i_a733_de352_rcq_encode(const struct sun60i_a733_de352_rcq_block *in,
    uint8_t out[A733_DE352_RCQ_DESCRIPTOR_BYTES])
{
	const uint64_t limit = UINT64_C(1) << 40;
	const uint32_t aperture = UINT32_C(0x400000);
	uint32_t words[4];
	uint8_t bytes[A733_DE352_RCQ_DESCRIPTOR_BYTES];

	if (in == NULL || out == NULL)
		return EINVAL;
	if (in->bytes == 0 || in->bytes > UINT32_C(0xffffff) ||
	    (in->bytes & 3) != 0 || (in->destination & 3) != 0 ||
	    (in->dma & 31) != 0)
		return EINVAL;
	if (in->dma >= limit || in->bytes > limit - in->dma ||
	    in->destination >= aperture || in->bytes > aperture - in->destination)
		return ERANGE;
	words[0] = (uint32_t)in->dma;
	words[1] = in->bytes | ((uint32_t)(in->dma >> 32) << 24);
	words[2] = in->dirty ? 1 : 0;
	words[3] = in->destination;
	/* Explicit wire order. Do not depend on host endianness or C bitfields. */
	for (u_int word = 0; word < __arraycount(words); word++) {
		for (u_int byte = 0; byte < 4; byte++)
			bytes[word * 4 + byte] = (uint8_t)(words[word] >> (byte * 8));
	}
	memcpy(out, bytes, sizeof(bytes));
	return 0;
}

int
sun60i_a733_de352_rcq_list_size(uint32_t count, uint32_t *out)
{
	uint64_t even, bytes;

	if (count == 0 || out == NULL)
		return EINVAL;
	even = ((uint64_t)count + 1) & ~UINT64_C(1);
	bytes = even * A733_DE352_RCQ_DESCRIPTOR_BYTES;
	if (bytes > UINT32_MAX)
		return EOVERFLOW;
	*out = (uint32_t)bytes;
	return 0;
}
