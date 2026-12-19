/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 */

#include <sys/param.h>
#ifdef _KERNEL
__KERNEL_RCSID(0, "$NetBSD$");
#include <sys/systm.h>
#else
#include <string.h>
#endif

#include "ivpu_fwimage.h"

#define IVPU_FW_BOOT_API_ID	0
#define IVPU_FW_JSM_API_ID	4

/* True if [addr, addr + size) is inside [start, start + len). */
static int
ivpu_fwimage_within(uint64_t addr, uint64_t size, uint64_t start, uint64_t len)
{

	return addr >= start && size <= len && addr - start <= len - size;
}

const char *
ivpu_fwimage_parse(const void *file, size_t size, struct ivpu_fwimage *out)
{
	const uint8_t *bytes = file;
	struct vpu_firmware_header hdr;
	uint64_t runtime_addr, runtime_size, load_addr, image_size;
	uint32_t boot, jsm;

	memset(out, 0, sizeof(*out));

	if (size <= IVPU_FW_IMAGE_OFFSET)
		return "file too short";
	memcpy(&hdr, bytes, sizeof(hdr));

	if (hdr.header_version != VPU_FW_HEADER_VERSION)
		return "unknown header version";

	runtime_addr = hdr.boot_params_load_address;
	runtime_size = hdr.runtime_size;
	load_addr = hdr.image_load_address;
	image_size = hdr.image_size;

	if (runtime_addr < IVPU_FW_RUNTIME_MIN ||
	    runtime_addr >= IVPU_FW_RUNTIME_END ||
	    (runtime_addr % IVPU_FW_ALIGN) != 0)
		return "bad runtime address";
	if (runtime_size < size || runtime_size > IVPU_FW_RUNTIME_MAX_SIZE ||
	    (runtime_size % IVPU_FW_ALIGN) != 0 ||
	    runtime_size > IVPU_FW_RUNTIME_END - runtime_addr)
		return "bad runtime size";
	if (image_size == 0 || image_size > size - IVPU_FW_IMAGE_OFFSET)
		return "image is larger than the file";
	/* The boot params use the first bytes of the runtime area. */
	if (!ivpu_fwimage_within(load_addr, image_size,
	    runtime_addr + sizeof(struct vpu_boot_params),
	    runtime_size - sizeof(struct vpu_boot_params)))
		return "image load address outside the runtime area";
	if (!ivpu_fwimage_within(hdr.entry_point, 4, load_addr, image_size))
		return "entry point outside the image";
	if (hdr.shave_nn_fw_size > IVPU_FW_SHAVE_NN_MAX)
		return "SHAVE area too large";

	boot = hdr.api_version[IVPU_FW_BOOT_API_ID];
	jsm = hdr.api_version[IVPU_FW_JSM_API_ID];
	if ((boot >> 16) != IVPU_FW_BOOT_MAJOR)
		return "unsupported boot API major version";
	if ((jsm >> 16) != IVPU_FW_JSM_MAJOR ||
	    (jsm & 0xffff) < IVPU_FW_JSM_MINOR_MIN)
		return "unsupported job queue API version";

	out->primary_preempt_size = hdr.preemption_buffer_1_max_size != 0 ?
	    hdr.preemption_buffer_1_max_size : hdr.preemption_buffer_1_size;
	out->secondary_preempt_size = hdr.preemption_buffer_2_max_size != 0 ?
	    hdr.preemption_buffer_2_max_size : hdr.preemption_buffer_2_size;
	if (out->primary_preempt_size > IVPU_FW_PREEMPT_MAX ||
	    out->secondary_preempt_size > IVPU_FW_PREEMPT_MAX)
		return "preemption buffer too large";

	out->runtime_addr = runtime_addr;
	out->runtime_size = runtime_size;
	out->image_load_offset = load_addr - runtime_addr;
	out->image_size = image_size;
	out->entry_point = hdr.entry_point;
	out->boot_api = boot;
	out->jsm_api = jsm;
	out->shave_nn_size = hdr.shave_nn_fw_size;
	memcpy(out->version, bytes + IVPU_FW_VERSION_OFFSET,
	    sizeof(out->version) - 1);

	return NULL;
}
