/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Written from the uses in the MIT-licensed sources,
 * not copied.
 */
/*
 * The widths of the bit fields follow the behaviour of a reference build:
 * the code tests and stores the truncated values.
 */
#ifndef _EMBERBSD_DISPNV50_ATOM_H_
#define _EMBERBSD_DISPNV50_ATOM_H_

#include <linux/err.h>
#include <linux/list.h>

#include <drm/drm_atomic.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_crtc.h>
#include <drm/drm_plane.h>

#include <dispnv50/crc.h>

/* State of one atomic commit. */
struct nv50_atom {
	struct drm_atomic_state state;

	struct list_head outp;		/* List of nv50_outp_atom. */
	bool lock_core;
	bool flush_disable;
};

#define nv50_atom(p) container_of((p), struct nv50_atom, state)

/* Methods of a head that a commit sets or clears. */
union nv50_head_atom_mask {
	struct {
		bool olut:1;
		bool core:1;
		bool curs:1;
		bool view:1;
		bool mode:1;
		bool base:1;
		bool ovly:1;
		bool dither:1;
		bool procamp:1;
		bool crc:1;
		bool or:1;
	};
	u16 mask;
};

/* Raster of a mode, in the terms of the head methods. */
struct nv50_head_mode {
	bool interlace;
	u32 clock;			/* kHz */

	struct {
		u16 active;
		u16 synce;
		u16 blanke;
		u16 blanks;
	} h;

	struct {
		u32 active;
		u16 synce;
		u16 blanke;
		u16 blanks;
		u16 blank2s;
		u16 blank2e;
		u16 blankus;
	} v;
};

/*
 * State of a head.  head.c compares wndw, core, curs and olut with
 * memcmp().
 */
struct nv50_head_atom {
	struct drm_crtc_state state;

	/* Bit masks of window ids. */
	struct {
		u32 mask;		/* Windows on this head. */
		u32 owned;		/* Windows wired to this head. */
		u32 olut;		/* Windows that take the output LUT. */
	} wndw;

	/*
	 * Input and output size of the viewport.  head.c computes the
	 * scaling ratios with the signed arithmetic of these 16-bit fields.
	 */
	struct {
		u16 iW;
		u16 iH;
		u16 oW;
		u16 oH;
	} view;

	struct nv50_head_mode mode;

	struct {
		u64 offset:40;
		u64 buffer:1;		/* Which of the two LUT buffers. */
		u64 mode:4;
		u64 size:11;
		u64 range:2;
		u64 output_mode:2;
		void (*load)(struct drm_color_lut *, int, void __iomem *);
		u32 handle;
		bool visible;
	} olut;

	/* Surface of the core channel, GF100 and older generations. */
	struct {
		u64 offset:40;
		u32 handle;
		u32 blocks:12;
		u32 pitch:20;
		u16 x;
		u16 y;
		u16 w;
		u16 h;
		u8 format;
		u8 kind:7;
		u8 layout:1;
		u8 blockh:4;
		bool visible;
	} core;

	struct {
		u64 offset:40;
		u32 handle;
		u8 format;
		u8 layout:2;
		bool visible;
	} curs;

	/* Primary plane before GV100. */
	struct {
		u16 x;
		u16 y;
		u16 w;
		u16 h;
		u8 depth;
		u8 cpp;
	} base;

	struct {
		u8 cpp;
	} ovly;

	struct {
		u8 enable:1;
		u8 bits:2;
		u8 mode:4;
	} dither;

	struct {
		struct {
			u16 cos:12;
			u16 sin:12;
		} sat;
	} procamp;

	struct nv50_crc_atom crc;

	/* Output resource. */
	struct {
		u8 nhsync:1;
		u8 nvsync:1;
		u8 depth:4;
		u8 crc_raster:2;
		u8 bpc;
	} or;

	struct {
		int pbn;
		u8 tu:6;
	} dp;

	union nv50_head_atom_mask set, clr;
};

#define nv50_head_atom(p) container_of((p), struct nv50_head_atom, state)

static inline struct nv50_head_atom *
nv50_head_atom_get(struct drm_atomic_state *state, struct drm_crtc *crtc)
{
	struct drm_crtc_state *statec = drm_atomic_get_crtc_state(state, crtc);

	if (IS_ERR(statec))
		return ERR_CAST(statec);
	return nv50_head_atom(statec);
}

/* The new state of a CRTC that the commit already holds. */
static inline struct nv50_head_atom *
nv50_head_atom_get_new(struct drm_atomic_state *state, struct drm_crtc *crtc)
{
	return nv50_head_atom(drm_atomic_get_new_crtc_state(state, crtc));
}

/* Methods of a window that a commit sets or clears. */
union nv50_wndw_atom_mask {
	struct {
		bool ntfy:1;
		bool sema:1;
		bool xlut:1;
		bool csc:1;
		bool image:1;
		bool scale:1;
		bool point:1;
		bool blend:1;
	};
	u8 mask;
};

/*
 * State of a window (a plane).  wndw.c compares scale, blend and point with
 * memcmp().
 */
struct nv50_wndw_atom {
	struct drm_plane_state state;

	struct drm_property_blob *ilut;
	bool visible;

	/* Completion notifier. */
	struct {
		u32 handle;
		u16 offset:12;
		u16 awaken:1;
	} ntfy;

	struct {
		u32 handle;
		u16 offset:12;
		u32 acquire;
		u32 release;
	} sema;

	/* Input LUT; on the older classes the base or output LUT. */
	struct {
		u32 handle;
		struct {
			u64 offset:40;
			u64 buffer:1;	/* Which of the two LUT buffers. */
			u64 enable:2;
			u64 mode:4;
			u64 size:11;
			u64 range:2;
			u64 output_mode:2;
			void (*load)(struct drm_color_lut *, int,
			    void __iomem *);
		} i;
	} xlut;

	struct {
		u32 matrix[12];		/* 3x4, S15.16 or the class format. */
		bool valid;
	} csc;

	/*
	 * Framebuffer.  The code uses only entry 0.  wndw.c clears the whole
	 * handle array; a reference build clears and copies six entries.
	 */
	struct {
		u64 offset[6];
		u32 handle[6];
		u32 pitch[4];
		u16 blocks[4];
		u16 w;
		u16 h;
		u8 mode:2;
		u8 interval:4;
		u8 colorspace:2;
		u8 format;
		u8 kind:7;
		u8 layout:1;
		u8 blockh:4;
	} image;

	struct {
		u16 sx;
		u16 sy;
		u16 sw;
		u16 sh;
		u16 dw;
		u16 dh;
	} scale;

	struct {
		u16 x;
		u16 y;
	} point;

	struct {
		u8 depth;
		u8 k1;
		u8 src_color:4;
		u8 dst_color:4;
	} blend;

	union nv50_wndw_atom_mask set, clr;
};

#define nv50_wndw_atom(p) container_of((p), struct nv50_wndw_atom, state)

/* Change of one output (encoder) in a commit. */
union nv50_outp_atom_mask {
	struct {
		bool ctrl:1;
	};
	u8 mask;
};

struct nv50_outp_atom {
	struct list_head head;		/* On nv50_atom.outp. */

	struct drm_encoder *encoder;
	bool enabled;
	bool disabled;

	union nv50_outp_atom_mask set, clr;
};

#endif
