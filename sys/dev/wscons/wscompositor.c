/* $NetBSD$ */
/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Connects a pixel processor, which can copy and blend rectangles without the
 * CPU, with the framebuffer drivers.  A system has at most one of them.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/errno.h>
#include <sys/systm.h>

#include <dev/wscons/wscompositorvar.h>

static const struct wscompositor *wscompositor;

int
wscompositor_register(const struct wscompositor *wc)
{

	if (atomic_cas_ptr(&wscompositor, NULL, __UNCONST(wc)) != NULL)
		return EEXIST;
	return 0;
}

bool
wscompositor_available(void)
{

	return atomic_load_consume(&wscompositor) != NULL;
}

int
wscompositor_run(const struct wscompositor_op *ops, size_t count)
{
	const struct wscompositor *wc = atomic_load_consume(&wscompositor);

	if (wc == NULL)
		return ENODEV;
	return (*wc->wc_run)(wc->wc_cookie, ops, count);
}

/* Find a rectangle in one of the areas.  It must be fully in this area. */
static int
wscompositor_find(const struct wscompositor_area *areas, size_t nareas,
    uint64_t offset, uint32_t pitch, uint32_t width, uint32_t height,
    unsigned int bytes, paddr_t *pa)
{
	const uint64_t size =
	    ((uint64_t)(height - 1) * pitch + width) * bytes;

	if (pitch < width || pitch > WSCOMPOSE_MAX_PITCH || offset % bytes != 0)
		return EINVAL;
	for (size_t i = 0; i < nareas; i++) {
		const struct wscompositor_area *wa = &areas[i];

		if (offset < wa->wa_offset ||
		    offset - wa->wa_offset >= wa->wa_size)
			continue;
		if (size > wa->wa_size - (offset - wa->wa_offset))
			return EFAULT;
		*pa = wa->wa_pa + (paddr_t)(offset - wa->wa_offset);
		return 0;
	}
	return EFAULT;
}

/* Check a request of a program and convert its offsets to addresses. */
int
wscompositor_translate(const struct wsdisplayio_compose_op *in,
    const struct wscompositor_area *areas, size_t nareas,
    struct wscompositor_op *out)
{
	int error;

	if (in->width == 0 || in->width > WSCOMPOSE_MAX_EXTENT ||
	    in->height == 0 || in->height > WSCOMPOSE_MAX_EXTENT ||
	    in->opacity > 255 || in->color > 0xffff || in->reserved != 0)
		return EINVAL;
	*out = (struct wscompositor_op){
		.op = in->op, .width = in->width, .height = in->height,
		.src_pitch = in->src_pitch, .dst_pitch = in->dst_pitch,
		.opacity = in->opacity, .color = in->color,
	};
	switch (in->op) {
	case WSCOMPOSE_FILL:
		break;
	case WSCOMPOSE_COPY:
	case WSCOMPOSE_BLEND:
		error = wscompositor_find(areas, nareas, in->src, in->src_pitch,
		    in->width, in->height, in->op == WSCOMPOSE_BLEND ? 4 : 2,
		    &out->src);
		if (error)
			return error;
		break;
	default:
		return EINVAL;
	}
	return wscompositor_find(areas, nareas, in->dst, in->dst_pitch,
	    in->width, in->height, 2, &out->dst);
}
