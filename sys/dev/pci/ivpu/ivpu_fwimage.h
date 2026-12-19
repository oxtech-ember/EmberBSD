/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Firmware image checks.  This code has no kernel dependency, thus a host
 * test builds it too.
 */

#ifndef _DEV_PCI_IVPU_FWIMAGE_H_
#define _DEV_PCI_IVPU_FWIMAGE_H_

#include "ivpu_fwapi.h"

/* The image body starts at this offset in the file. */
#define IVPU_FW_IMAGE_OFFSET	8192
#define IVPU_FW_VERSION_OFFSET	4096
#define IVPU_FW_VERSION_STR_SIZE 256
/* The NPU MMU page size.  The host page size can differ. */
#define IVPU_FW_ALIGN		4096

#define IVPU_FW_RUNTIME_MIN	(2UL * 1024 * 1024 * 1024)
#define IVPU_FW_RUNTIME_END	(3UL * 1024 * 1024 * 1024 - 256 * 1024 * 1024)
#define IVPU_FW_RUNTIME_MAX_SIZE (512UL * 1024 * 1024)
#define IVPU_FW_SHAVE_NN_MAX	(2UL * 1024 * 1024)
#define IVPU_FW_PREEMPT_MAX	(64UL * 1024 * 1024)

/* The oldest job queue API with the hardware scheduler, which is required. */
#define IVPU_FW_JSM_MAJOR	3
#define IVPU_FW_JSM_MINOR_MIN	24
#define IVPU_FW_BOOT_MAJOR	3

struct ivpu_fwimage {
	uint64_t	runtime_addr;	/* NPU address of the boot params */
	uint64_t	runtime_size;
	uint64_t	image_load_offset; /* from runtime_addr */
	uint64_t	image_size;
	uint64_t	entry_point;
	uint32_t	boot_api;	/* major << 16 | minor */
	uint32_t	jsm_api;
	uint32_t	shave_nn_size;
	uint32_t	primary_preempt_size;
	uint32_t	secondary_preempt_size;
	char		version[IVPU_FW_VERSION_STR_SIZE];
};

/*
 * Check a complete firmware file.  Return NULL and fill *out, or return the
 * reason for rejection.  The function reads only file[0 .. size).
 */
const char *ivpu_fwimage_parse(const void *file, size_t size,
    struct ivpu_fwimage *out);

#endif /* !_DEV_PCI_IVPU_FWIMAGE_H_ */
