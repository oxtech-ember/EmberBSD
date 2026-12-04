/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DEV_IC_CIXVPU_HEVC_HEADERS_H_
#define _DEV_IC_CIXVPU_HEVC_HEADERS_H_

#include <sys/types.h>

/* Single-layer Main encoder, VPS/SPS IDs 0..15 and PPS IDs 0..63. */
struct cixvpu_hevc_set {
	uint16_t offset, bytes;
	uint8_t parent;
};
struct cixvpu_hevc_headers {
	struct cixvpu_hevc_set sets[16 + 16 + 64];
	uint8_t data[4096];
	uint16_t used;
};

/* Called for each complete Annex B access unit in stream order, before its
 * CAPTURE ticket is returned. A zeroed cache starts a new firmware session. */
int cixvpu_hevc_repeat_headers(struct cixvpu_hevc_headers *, uint8_t *,
    size_t, size_t *);

#endif
