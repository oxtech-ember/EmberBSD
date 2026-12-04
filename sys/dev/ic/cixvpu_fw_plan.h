/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: original bounded firmware layout planner, AI-assisted. */
#ifndef _DEV_IC_CIXVPU_FW_PLAN_H_
#define _DEV_IC_CIXVPU_FW_PLAN_H_

#include "cixvpu_fw.h"
#include "cixvpu_mmu.h"

#define CIXVPU_FW_PLAN_MAX_CORES 4U
#define CIXVPU_FW_PLAN_MAX_PAGES 2048U
/* Bound total wired memory for a session with caller-sized work areas. */
#define CIXVPU_FW_SESSION_MAX_PAGES 32768U
#define CIXVPU_FW_PROTECTED_WORK_BASE UINT32_C(0x24800000)
#define CIXVPU_FW_PLAN_NO_CORE UINT32_MAX

/* Closed arena: RESIZE_SIZE is mapped before exposure; CAPACITY reserves VA. */
#define CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS UINT32_C(0x20000000)
#define CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_SIZE UINT32_C(0x00020000)
#define CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY UINT32_C(0x04000000)
#define CIXVPU_FW_PLAN_BOOT_RPC_REGION 0U
#define CIXVPU_FW_PLAN_BOOT_RPC_LOG2_ALIGNMENT 22U
#define CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE UINT32_C(0x00080000)
#define CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_PAGES \
    (CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_SIZE / CIXVPU_FW_PAGE_SIZE)
#define CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES \
    (CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE / CIXVPU_FW_PAGE_SIZE)
/* Streaming firmware can grow its first object across two MMU leaves. */
#define CIXVPU_FW_SESSION_BOOT_RPC_PAGES 2048U
/* Compatibility name for the initial ALLOC request, not physical backing. */
#define CIXVPU_FW_PLAN_BOOT_RPC_PAGES CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_PAGES

/* Exact second object, after the first logical capacity reservation. */
#define CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS UINT32_C(0x24000000)
#define CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE UINT32_C(0x00004000)
#define CIXVPU_FW_PLAN_BOOT_RPC_SECOND_LOG2_ALIGNMENT 12U
#define CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES 4U

/* Observed frame RPC. Reserve the maximum VA, back only the initial pages. */
#define CIXVPU_FW_PLAN_FRAME_RPC_ADDRESS (CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS + \
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE)
#define CIXVPU_FW_PLAN_FRAME_RPC_SIZE UINT32_C(19176)
#define CIXVPU_FW_PLAN_FRAME_RPC_CAPACITY UINT32_C(1733208)
#define CIXVPU_FW_PLAN_RPC_PAGE_COUNT(n) \
    (((n) + CIXVPU_FW_PAGE_SIZE - 1) / CIXVPU_FW_PAGE_SIZE)
#define CIXVPU_FW_PLAN_FRAME_RPC_AUX_ADDRESS (CIXVPU_FW_PLAN_FRAME_RPC_ADDRESS + \
    CIXVPU_FW_PLAN_RPC_PAGE_COUNT(CIXVPU_FW_PLAN_FRAME_RPC_CAPACITY) * \
    CIXVPU_FW_PAGE_SIZE)
#define CIXVPU_FW_PLAN_FRAME_RPC_AUX_SIZE UINT32_C(128)
#define CIXVPU_FW_PLAN_FRAME_RPC_AUX_CAPACITY UINT32_C(65536)
#define CIXVPU_FW_PLAN_FRAME_RPC_THIRD_ADDRESS (CIXVPU_FW_PLAN_FRAME_RPC_AUX_ADDRESS + \
    CIXVPU_FW_PLAN_FRAME_RPC_AUX_CAPACITY)
#define CIXVPU_FW_PLAN_FRAME_RPC_THIRD_SIZE UINT32_C(384)
#define CIXVPU_FW_PLAN_FRAME_RPC_THIRD_CAPACITY UINT32_C(24576)
#define CIXVPU_FW_PLAN_FRAME_RPC_THIRD_INSTANCES 2U
#define CIXVPU_FW_PLAN_FRAME_RPC_PAGES \
    (CIXVPU_FW_PLAN_RPC_PAGE_COUNT(CIXVPU_FW_PLAN_FRAME_RPC_SIZE) + \
    CIXVPU_FW_PLAN_RPC_PAGE_COUNT(CIXVPU_FW_PLAN_FRAME_RPC_AUX_SIZE) + \
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_INSTANCES * \
    CIXVPU_FW_PLAN_RPC_PAGE_COUNT(CIXVPU_FW_PLAN_FRAME_RPC_THIRD_SIZE))

struct cixvpu_fw_rpc_object {
	uint32_t size, capacity, address, instances;
};
/* Both the page tables and the RPC reply use this reserved virtual stride. */
static inline uint32_t
cixvpu_fw_rpc_address(const struct cixvpu_fw_rpc_object *object,
    unsigned int instance)
{
	return object->address + instance *
	    CIXVPU_FW_PLAN_RPC_PAGE_COUNT(object->capacity) * CIXVPU_FW_PAGE_SIZE;
}

#define CIXVPU_FW_FRAME_RPC_COUNT 3U
extern const struct cixvpu_fw_rpc_object
    cixvpu_fw_frame_rpc_objects[CIXVPU_FW_FRAME_RPC_COUNT];

/* Protocol v3, union mve_rpc_params. Values are firmware byte counts. */
enum cixvpu_rpc_memory_op {
	CIXVPU_RPC_MEM_ALLOC = 2,
	CIXVPU_RPC_MEM_RESIZE = 3,
	CIXVPU_RPC_MEM_FREE = 4
};
/* Allocation is local to one session. Committed and reserved extents are
 * page rounded, and describe the request, not the state of a DMA mapping. */
struct cixvpu_rpc_request {
	uint32_t call, address, bytes, capacity, region, alignment;
};
struct cixvpu_rpc_reservation {
	uint32_t base, bytes;
};
struct cixvpu_rpc_extent {
	uint32_t address, committed, reserved;
};
int cixvpu_rpc_decode_memory(uint32_t, const uint8_t *, size_t,
    struct cixvpu_rpc_request *);
int cixvpu_rpc_fit(const struct cixvpu_rpc_reservation *,
    const struct cixvpu_rpc_request *, uint32_t, struct cixvpu_rpc_extent *);
int cixvpu_rpc_resize_extent(const struct cixvpu_rpc_extent *,
    const struct cixvpu_rpc_request *, uint32_t *);

/* Optional stopped-only local slot layout, not an encoder geometry default. */
#define CIXVPU_FW_PLAN_FRAME_ADDRESS UINT32_C(0x70000000)
#define CIXVPU_FW_PLAN_BITSTREAM_ADDRESS UINT32_C(0x24400000)
/* Region 1 work starts after both leaves reserved for Y/UV. */
#define CIXVPU_FW_PLAN_OUTBUF_ADDRESS UINT32_C(0x70800000)
#define CIXVPU_FW_PLAN_OUTBUF_PAGES 256U /* Fixed one-frame probe. */
#define CIXVPU_FW_PLAN_OUTBUF_REGION 1U
/* Maximum mapped bytes of a single Y, UV or bitstream firmware slot. */
#define CIXVPU_FW_SLOT_MAX_BYTES UINT32_C(0x00400000)
struct cixvpu_fw_slot_request {
	uint32_t width, height, stride_y, stride_uv, bitstream_bytes;
};
enum cixvpu_fw_slot_id {
	CIXVPU_FW_SLOT_Y, CIXVPU_FW_SLOT_UV, CIXVPU_FW_SLOT_BITSTREAM
};
struct cixvpu_fw_slot_span {
	uint32_t address, bytes, rounded_bytes, first_backing, pages;
};

enum cixvpu_fw_plan_role {
	CIXVPU_FW_PLAN_TEXT,
	CIXVPU_FW_PLAN_PRIVATE,
	CIXVPU_FW_PLAN_SHARED,
	CIXVPU_FW_PLAN_MSG_HOST,
	CIXVPU_FW_PLAN_MSG_MVE,
	CIXVPU_FW_PLAN_BUF_IN_HOST,
	CIXVPU_FW_PLAN_BUF_IN_MVE,
	CIXVPU_FW_PLAN_BUF_OUT_HOST,
	CIXVPU_FW_PLAN_BUF_OUT_MVE,
	CIXVPU_FW_PLAN_RPC,
	CIXVPU_FW_PLAN_PRINT,
	CIXVPU_FW_PLAN_RPC_DATA,
	CIXVPU_FW_PLAN_ROOT,
	CIXVPU_FW_PLAN_LEAF,
	CIXVPU_FW_PLAN_RPC_SECOND_DATA,
	CIXVPU_FW_PLAN_FRAME_Y,
	CIXVPU_FW_PLAN_FRAME_UV,
	CIXVPU_FW_PLAN_BITSTREAM,
	CIXVPU_FW_PLAN_FRAME_RPC_DATA
};

/* Immutable value, opaque by contract. Getters recheck all layout fields. */
struct cixvpu_fw_plan {
	struct cixvpu_fw_info info;
	uint32_t cores;
	uint32_t boot_rpc;             /* Closed reserve profile: exactly 0 or 1. */
	uint32_t backing_pages;
	uint32_t mappings;
	uint32_t slots_enabled;        /* Exactly0/1; disabled request is all zero. */
	uint32_t outbuf_pages;
	uint32_t protected_pages;      /* Nonzero for a general frame session. */
	uint32_t tables;               /* ROOT and all mapped leaf tables. */
	struct cixvpu_fw_slot_request slots;
};

struct cixvpu_fw_plan_page {
	uint32_t backing_index;
	enum cixvpu_fw_plan_role role;
	uint32_t core;                 /* NO_CORE for shared/common/root pages. */
	uint32_t ordinal;              /* Page ordinal within its backing role. */
	uint32_t image_offset;         /* TEXT only; all other pages are zeroed. */
	uint32_t image_bytes;          /* Copy only these bytes, zero the rest. */
	uint32_t leaf_address;         /* LEAF only: aligned 4 MiB coverage base. */
	unsigned int attribute;
	unsigned int permission;
};

struct cixvpu_fw_plan_mapping {
	uint32_t address;              /* Firmware VA, never a DMA bus address. */
	uint32_t backing_index;
	uint32_t leaf_backing_index;
	enum cixvpu_fw_plan_role role;
	unsigned int attribute;
	unsigned int permission;
};

/*
 * Pure protocol-3 layout: contiguous cores 0..cores-1, seven common pages,
 * 128 print pages and root plus cores+1 leaf tables. No memory allocation,
 * firmware copy, DMA address, PTE encoding, device I/O or execution occurs.
 * Call the unchanged parser, then require text at core_base+0x1000 to fit
 * before BSS and inside the 1 MiB core region. Trailing image bytes retain
 * parser semantics. A future loader owns its staging-size limit.
 *
 * Page enumeration is the unique allocation/free owner list. Mapping
 * enumeration may alias TEXT/SHARED backing across cores; never free from
 * that list. Table page attributes describe ROOT's L0 pointer and LEAF's
 * root link. Data page attributes describe leaf PTEs. These attributes do
 * not assert host DMA coherency. The caller supplies validated bus addresses
 * only in a later stopped-device MMU construction stage.
 *
 * Outputs remain unchanged on any error. Treat a successful plan as immutable.
 * Getters reject inconsistent or out-of-range layout fields, including counts;
 * this is not authentication of a caller-modified but self-consistent plan.
 * Return EINVAL for invalid input, E2BIG for the backing-page quota, or
 * ERANGE for an enumeration index outside the validated plan.
 */
int cixvpu_fw_plan_build(const void *, size_t, unsigned int,
    struct cixvpu_fw_plan *);
/*
 * Pure one-core protocol-3.5 closed reserve variant.
 * Adds 128 SHARED_RW/WRITE pages at ADDRESS and four at SECOND_ADDRESS,
 * each arena with a separate PRIVATE/READ leaf.
 * Initial ALLOC remains 128 KiB; measured RESIZE backing is 512 KiB.
 * The complete [ADDRESS, ADDRESS+CAPACITY) interval is logically reserved.
 * The 128-to-512 KiB tail is RW before exposure, unlike reference growth
 * from no-access PTEs. The remaining reserve entries stay invalid/zero, unlike
 * the reference's dummy-PA no-access encoding. No memory allocation, live PTE
 * update, resize/free operation or RPC occurs in this pure planner.
 */
int cixvpu_fw_plan_build_boot_rpc(const void *, size_t, unsigned int,
    struct cixvpu_fw_plan *);
/*
 * Pure one-core protocol3.5 boot_rpc1 slot variant. Positive even dimensions
 * <=65535 and int32 positive strides>=width. Capacity is explicit, not a board
 * default. Y/UV required bytes are stride*rows, rounded separately for storage.
 * Y starts FRAME_ADDRESS; UV follows rounded Y. They fit one4MiB leaf.
 * BITSTREAM starts BITSTREAM_ADDRESS and fits one4MiB leaf. Both exclude the
 * full64MiB RPC logical reserve and second16KiB object. New unique data pages
 * precede ROOT and two leaves follow the existing leaves; the2048-page quota
 * includes them. PTE attributes are SHARED_RW/WRITE, not a host sync assertion.
 * Existing builders retain their indices, counts and mappings with slots off.
 *
 * Neither allocation, input copy, preparation nor sync is added. Existing native
 * consumers reject this new profile; no active attachment or GO selects it.
 * slot returns checked firmware VA metadata, never a KVA, bus address or owner
 * capability. It returns ENOTSUP with slots off, ERANGE for an unknown slot.
 * New builder/slot reject output overlap with the request, plan or inspected
 * image header. The parser still reads only the header, not the claimed extent. All errors preserve out.
 * Getters recheck metadata; this is not caller-pointer authentication.
 */
int cixvpu_fw_plan_build_frame_slots(const void *, size_t, unsigned int,
    const struct cixvpu_fw_slot_request *, struct cixvpu_fw_plan *);
/* Adds the fixed-size region 1 work area used by the diagnostic probe. */
int cixvpu_fw_plan_build_frame_probe(const void *, size_t, unsigned int,
    const struct cixvpu_fw_slot_request *, struct cixvpu_fw_plan *);
/*
 * The session owns separate region 0 and 1 work areas for its lifetime.
 * Both sizes are in 4 KiB pages. The total wired-page quota includes the
 * firmware, image slots and MMU tables. E2BIG preserves the caller's plan.
 */
int cixvpu_fw_plan_build_frame_session(const void *, size_t, unsigned int,
    const struct cixvpu_fw_slot_request *, uint32_t protected_pages,
    uint32_t outbuf_pages, struct cixvpu_fw_plan *);
int cixvpu_fw_plan_slot(const struct cixvpu_fw_plan *, unsigned int,
    struct cixvpu_fw_slot_span *);
int cixvpu_fw_plan_page(const struct cixvpu_fw_plan *, unsigned int,
    struct cixvpu_fw_plan_page *);
int cixvpu_fw_plan_mapping(const struct cixvpu_fw_plan *, unsigned int,
    struct cixvpu_fw_plan_mapping *);

#endif
