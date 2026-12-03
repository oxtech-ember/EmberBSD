/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_WIRE_IF900D_H_
#define _EMBERBSD_NVIF_WIRE_IF900D_H_
#include <linux/types.h>
#include <nvif/if000c.h>

struct gf100_vmm_vn {
};

struct gf100_vmm_map_vn {
};

struct gf100_vmm_map_v0 {
	__u8 version;
	__u8 vol;
	__u8 ro;
	__u8 priv;
	__u8 kind;
};

#endif
