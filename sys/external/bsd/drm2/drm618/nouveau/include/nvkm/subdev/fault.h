/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _EMBERBSD_NVKM_FAULT_HOST_H_
#define _EMBERBSD_NVKM_FAULT_HOST_H_
#include <core/event.h>
#include <core/subdev.h>

#define NVKM_FAULT_BUFFER_EVENT_PENDING (1U << 0)

/* Decoded software state. The GPU fault ring has its own wire format. */
struct nvkm_fault_data {
	u64 time;
	u64 inst;
	u64 addr;
	u8 valid;
	u8 reason;
	u8 client;
	u8 access;
	u8 engine;
	u8 gpc;
	u8 hub;
};

struct nvkm_fault {
	struct nvkm_subdev subdev;
	const struct nvkm_fault_func *func;
	struct nvkm_inth info_fault;
	struct nvkm_fault_buffer *buffer[2];
	int buffer_nr;
	struct nvkm_event event;
	struct work_struct nrpfb_work;
	struct nvkm_event_ntfy nrpfb;
	struct nvkm_device_oclass user;
};
int gp100_fault_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_fault **);
int gp10b_fault_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_fault **);
int gv100_fault_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_fault **);
int tu102_fault_new(struct nvkm_device *, enum nvkm_subdev_type, int, struct nvkm_fault **);
#endif
