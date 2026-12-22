/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted; independent DE3.52 data encoding. */
#ifndef _SUN60I_A733_DE352_H
#define _SUN60I_A733_DE352_H

#define A733_DE352_RCQ_DESCRIPTOR_BYTES 16

struct sun60i_a733_de352_rgb {
	uint32_t width, height, pitch;
	/* Device-visible address and mapped bytes, not a CPU physical pointer. */
	uint64_t dma, mapped_bytes;
};

struct sun60i_a733_de352_rgb_words {
	/* Values only. The caller owns each register and preserves other fields. */
	uint32_t attribute, size, coordinate, pitch;
	uint32_t address_low, address_high_byte;
	uint32_t bottom_low, bottom_high_byte, fill_color;
	uint32_t channel_size, coarse_horizontal, coarse_vertical;
	uint64_t required_bytes;
};

enum sun60i_a733_de352_matrix {
	A733_DE352_RGB, A733_DE352_BT601, A733_DE352_BT709
};

/* A YUV 4:2:0 source and its place on the screen. RGB leaves it zero. */
struct sun60i_a733_de352_video {
	enum sun60i_a733_de352_matrix matrix;
	/* One plane with Cb and Cr pairs (NV12). It uses only element zero. */
	bool pairs;
	/* Byte offsets of Cb and Cr from the luma address. */
	uint32_t offset[2], pitch[2];
	uint32_t x, y, width, height;
};

/*
 * One list carries every register that differs between the RGB and the video
 * path. Each frame is then complete, whatever the previous frame was.
 */
struct sun60i_a733_de352_block {
	uint32_t reg, words;
};
enum {
	A733_DE352_W_RGB = 0,		/* UCH0 layer 0 */
	A733_DE352_W_PIPE = 7,		/* blender pipe 0 */
	A733_DE352_W_ROUTE = 11,
	A733_DE352_W_VIDEO = 12,	/* VCH1 layer 0 */
	A733_DE352_W_WINDOW = 24,
	A733_DE352_W_CSC = 36,
	A733_DE352_W_SCALER = 53,
	A733_DE352_W_SCALER_MODE = 54,
	A733_DE352_W_SCALER_OUT = 55,
	A733_DE352_W_LUMA = 57,
	A733_DE352_W_CHROMA = 64,
	A733_DE352_W_LUMA_H = 71,
	A733_DE352_W_LUMA_V = 103,
	A733_DE352_W_CHROMA_H = 135,
	A733_DE352_WORDS = 167,
	A733_DE352_BLOCKS = 14,
	A733_DE352_RGB_ADDRESS = A733_DE352_W_RGB + 4,
	A733_DE352_VIDEO_ADDRESS = A733_DE352_W_VIDEO + 6,
	A733_DE352_LIST_BYTES =
	    A733_DE352_BLOCKS * A733_DE352_RCQ_DESCRIPTOR_BYTES
};
extern const struct sun60i_a733_de352_block
    sun60i_a733_de352_blocks[A733_DE352_BLOCKS];

struct sun60i_a733_de352_rcq_block {
	uint64_t dma;
	uint32_t bytes;
	/* Register offset from DE base, not an absolute CPU address. */
	uint32_t destination;
	bool dirty;
};

/* No function below performs I/O, starts DMA or proves resource ownership. */
int sun60i_a733_de352_rgb_encode(const struct sun60i_a733_de352_rgb *,
    struct sun60i_a733_de352_rgb_words *);
/* A NULL layer selects the black background. */
void sun60i_a733_de352_rgb_list(const struct sun60i_a733_de352_rgb_words *,
    uint32_t, uint32_t, uint32_t[A733_DE352_WORDS]);
/* Return the bytes that all planes need, or zero for a bad layout. */
uint64_t sun60i_a733_de352_video_bytes(uint32_t, uint32_t, uint32_t,
    const struct sun60i_a733_de352_video *);
/*
 * The scaler reads source lines while the screen shows one output line.
 * Arguments: source width and height, output height, pixel clock, line total.
 */
bool sun60i_a733_de352_video_rate_ok(uint32_t, uint32_t, uint32_t, uint32_t,
    uint32_t);
/* The rgb structure supplies the luma size, pitch, address and bytes. */
int sun60i_a733_de352_video_list(const struct sun60i_a733_de352_rgb *,
    const struct sun60i_a733_de352_video *, uint32_t[A733_DE352_WORDS]);
int sun60i_a733_de352_rcq_encode(const struct sun60i_a733_de352_rcq_block *,
    uint8_t[A733_DE352_RCQ_DESCRIPTOR_BYTES]);
/* The final unused descriptor, if present, must be zero-filled by the caller. */
int sun60i_a733_de352_rcq_list_size(uint32_t, uint32_t *);

#endif
