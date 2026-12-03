/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVIF_WIRE_IFC00D_H_
#define _EMBERBSD_NVIF_WIRE_IFC00D_H_
#include <linux/types.h>
#include <nvif/if000c.h>
#define GP100_VMM_VN_FAULT_REPLAY NVIF_VMM_V0_MTHD(0)
#define GP100_VMM_VN_FAULT_CANCEL NVIF_VMM_V0_MTHD(1)

struct gp100_vmm_vn {
};

struct gp100_vmm_v0 {
	__u8 version;
	__u8 fault_replay;
};

struct gp100_vmm_map_vn {
};

struct gp100_vmm_map_v0 {
	__u8 version;
	__u8 vol;
	__u8 ro;
	__u8 priv;
	__u8 kind;
};

struct gp100_vmm_fault_replay_vn {
};

struct gp100_vmm_fault_cancel_v0 {
	__u8 version;
	__u8 hub;
	__u8 gpc;
	__u8 client;
	__u8 pad04[4];
	__u64 inst;
};

#endif
