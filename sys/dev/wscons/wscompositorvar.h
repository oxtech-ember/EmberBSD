/* $NetBSD$ */
/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _DEV_WSCONS_WSCOMPOSITORVAR_H_
#define _DEV_WSCONS_WSCOMPOSITORVAR_H_

#include <dev/wscons/wsconsio.h>

/* One operation of a pixel processor on physically contiguous memory. */
struct wscompositor_op {
	uint32_t	op;		/* WSCOMPOSE_* */
	uint32_t	width, height;
	uint32_t	src_pitch, dst_pitch;	/* pixels */
	uint32_t	opacity;	/* 0 to 255, not for a fill or a copy */
	uint32_t	color;		/* RGB565, for a fill or a mask */
	paddr_t		src, dst;
};

/* A driver of a pixel processor.  It keeps the caches coherent. */
struct wscompositor {
	void	*wc_cookie;
	/* Do all operations in sequence.  Can sleep. */
	int	(*wc_run)(void *, const struct wscompositor_op *, size_t);
};

/* Memory that a request can use, with its offset in the display mapping. */
struct wscompositor_area {
	uint64_t	wa_offset, wa_size;
	paddr_t		wa_pa;
};

/* Return the bytes for each pixel of the source, or 0 without a source. */
static inline unsigned int
wscompositor_source_bytes(uint32_t op)
{

	switch (op) {
	case WSCOMPOSE_COPY:
	case WSCOMPOSE_BLEND_RGB565:
		return 2;
	case WSCOMPOSE_BLEND:
		return 4;
	case WSCOMPOSE_MASK:
		return 1;
	default:
		return 0;
	}
}

int	wscompositor_register(const struct wscompositor *);
bool	wscompositor_available(void);
int	wscompositor_run(const struct wscompositor_op *, size_t);
int	wscompositor_translate(const struct wsdisplayio_compose_op *,
	    const struct wscompositor_area *, size_t, struct wscompositor_op *);

#endif /* _DEV_WSCONS_WSCOMPOSITORVAR_H_ */
