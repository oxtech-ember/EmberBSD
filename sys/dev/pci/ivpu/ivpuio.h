/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Userland interface of /dev/ivpu0.  The request numbers, structure layout
 * and constants agree with the Linux ivpu interface (DRM "intel_vpu"), so
 * that the Intel Level Zero driver needs only its platform port.  The ioctl
 * encoding is the BSD one.
 */

#ifndef _DEV_PCI_IVPU_IVPUIO_H_
#define _DEV_PCI_IVPU_IVPUIO_H_

#include <sys/types.h>
#include <sys/ioccom.h>

#define IVPU_DRIVER_NAME	"intel_vpu"
#define IVPU_DRIVER_DESC	"Driver for Intel NPU (Versatile Processing Unit)"
#define IVPU_DRIVER_MAJOR	1
#define IVPU_DRIVER_MINOR	0

/* Parameters for IVPU_IOCTL_GET_PARAM. */
#define IVPU_PARAM_DEVICE_ID		0
#define IVPU_PARAM_DEVICE_REVISION	1
#define IVPU_PARAM_PLATFORM_TYPE	2	/* 0: silicon */
#define IVPU_PARAM_CORE_CLOCK_RATE	3	/* Hz */
#define IVPU_PARAM_NUM_CONTEXTS		4
#define IVPU_PARAM_CONTEXT_BASE_ADDRESS	5
#define IVPU_PARAM_CONTEXT_ID		7
#define IVPU_PARAM_FW_API_VERSION	8	/* index: header API slot */
#define IVPU_PARAM_ENGINE_HEARTBEAT	9	/* index: engine */
#define IVPU_PARAM_UNIQUE_INFERENCE_ID	10
#define IVPU_PARAM_TILE_CONFIG		11
#define IVPU_PARAM_SKU			12
#define IVPU_PARAM_CAPABILITIES		13	/* index: capability */

#define IVPU_CAP_DMA_MEMORY_RANGE	2
#define IVPU_CAP_MANAGE_CMDQ		3

/* Flags for IVPU_IOCTL_BO_CREATE. */
#define IVPU_BO_HIGH_MEM	0x00000001	/* reachable by SHAVE */
#define IVPU_BO_MAPPABLE	0x00000002
#define IVPU_BO_DMA_MEM		0x00000004	/* 8 GiB+ DMA range */
#define IVPU_BO_CACHE_MASK	0x00030000
#define IVPU_BO_CACHED		0x00000000
#define IVPU_BO_WC		0x00020000
#define IVPU_BO_FLAGS		(IVPU_BO_HIGH_MEM | IVPU_BO_MAPPABLE | \
				 IVPU_BO_DMA_MEM | IVPU_BO_CACHE_MASK)

#define IVPU_ENGINE_COMPUTE	0

/* Job status values. */
#define IVPU_JOB_STATUS_SUCCESS	0
#define IVPU_JOB_STATUS_ABORTED	256

struct ivpu_drm_version {
	int	version_major;
	int	version_minor;
	int	version_patchlevel;
	size_t	name_len;
	char	*name;
	size_t	date_len;
	char	*date;
	size_t	desc_len;
	char	*desc;
};

struct ivpu_gem_close {
	uint32_t	handle;
	uint32_t	pad;
};

struct ivpu_param {
	uint32_t	param;
	uint32_t	index;
	uint64_t	value;
};

struct ivpu_bo_create_args {
	uint64_t	size;
	uint32_t	flags;
	uint32_t	handle;		/* out */
	uint64_t	vpu_addr;	/* out */
};

struct ivpu_bo_info_args {
	uint32_t	handle;
	uint32_t	flags;		/* out */
	uint64_t	vpu_addr;	/* out */
	uint64_t	mmap_offset;	/* out */
	uint64_t	size;		/* out */
};

struct ivpu_submit {
	uint64_t	buffers_ptr;	/* uint32_t handles */
	uint32_t	buffer_count;	/* first handle: command buffer */
	uint32_t	engine;
	uint32_t	flags;
	uint32_t	commands_offset;
	uint32_t	priority;	/* 0 default, 1 idle .. 4 realtime */
};

struct ivpu_bo_wait_args {
	uint32_t	handle;
	uint32_t	flags;
	int64_t		timeout_ns;	/* absolute, CLOCK_MONOTONIC */
	uint32_t	job_status;	/* out */
	uint32_t	pad;
};

#define IVPU_IOCTL_VERSION	_IOWR('d', 0x00, struct ivpu_drm_version)
#define IVPU_IOCTL_GEM_CLOSE	_IOW('d', 0x09, struct ivpu_gem_close)
#define IVPU_IOCTL_GET_PARAM	_IOWR('d', 0x40, struct ivpu_param)
#define IVPU_IOCTL_BO_CREATE	_IOWR('d', 0x42, struct ivpu_bo_create_args)
#define IVPU_IOCTL_BO_INFO	_IOWR('d', 0x43, struct ivpu_bo_info_args)
#define IVPU_IOCTL_SUBMIT	_IOW('d', 0x45, struct ivpu_submit)
#define IVPU_IOCTL_BO_WAIT	_IOWR('d', 0x46, struct ivpu_bo_wait_args)

#endif /* !_DEV_PCI_IVPU_IVPUIO_H_ */
