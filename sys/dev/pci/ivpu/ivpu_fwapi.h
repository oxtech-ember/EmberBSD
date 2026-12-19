/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * Wrapper for the imported Intel firmware interface headers.  They use the
 * short integer type names of their original environment.  Define the names
 * only for these headers.
 */

#ifndef _DEV_PCI_IVPU_FWAPI_H_
#define _DEV_PCI_IVPU_FWAPI_H_

#ifdef _KERNEL
#include <sys/types.h>
#else
#include <stdint.h>
#endif

#define u8	uint8_t
#define u16	uint16_t
#define u32	uint32_t
#define u64	uint64_t
#define s32	int32_t

#include <external/mit/intel_npu/include/vpu_boot_api.h>
#include <external/mit/intel_npu/include/vpu_jsm_api.h>

#undef u8
#undef u16
#undef u32
#undef u64
#undef s32

#endif /* !_DEV_PCI_IVPU_FWAPI_H_ */
