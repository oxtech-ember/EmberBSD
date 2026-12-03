/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_WIRE_IF900B_H_
#define _EMBERBSD_NVIF_WIRE_IF900B_H_
#include <linux/types.h>
#include <nvif/if000a.h>

struct gf100_mem_vn {
};

struct gf100_mem_v0 {
	__u8 version;
	__u8 contig;
};

struct gf100_mem_map_vn {
};

struct gf100_mem_map_v0 {
	__u8 version;
	__u8 ro;
	__u8 kind;
};

#endif
