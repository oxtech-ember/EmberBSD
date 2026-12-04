/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: original bounded firmware layout planner, AI-assisted. */
#ifdef _KERNEL
#include <sys/null.h>
#include <sys/errno.h>
#else
#include <errno.h>
#endif
#include "cixvpu_fw_plan.h"

/*
 * Layout facts: protocol-3 regions and fw_map_core/map_protocol in the
 * maintained CIX codec, revision 57e018a398248d7e5e4d798610df79a557c0629f.
 * No GPL implementation is copied. In particular, shared BSS uses PRIVATE
 * PTE attributes; only its backing ownership is shared between cores.
 */
#define PLAN_COMMON_PAGES 7U
#define PLAN_PRINT_PAGES 128U
#define PLAN_CORE_STRIDE UINT32_C(0x01000000)
#define PLAN_COMMON_BASE UINT32_C(0x10079000)
#define PLAN_PRINT_BASE UINT32_C(0x10100000)
#define PLAN_COMMON_LEAF UINT32_C(0x10000000)
#define PLAN_LEAF_BYTES CIXVPU_FW_SLOT_MAX_BYTES
#define PLAN_FRAME_LEAVES 2U

static uint32_t
rpc_word(const uint8_t *field)
{
	return (uint32_t)field[0] | (uint32_t)field[1] << 8 |
	    (uint32_t)field[2] << 16 | (uint32_t)field[3] << 24;
}

static uint64_t
rpc_align(uint32_t value, uint32_t alignment)
{
	return ((uint64_t)value + alignment - 1) & ~(uint64_t)(alignment - 1);
}

int
cixvpu_rpc_decode_memory(uint32_t call, const uint8_t *wire, size_t size,
    struct cixvpu_rpc_request *out)
{
	struct cixvpu_rpc_request r = { .call = call };

	if (wire == NULL || out == NULL)
		return EINVAL;
	switch (call) {
	case CIXVPU_RPC_MEM_ALLOC:
		if (size != 12 || wire[8] > 1 || wire[9] >= 32)
			return EPROTO;
		r.bytes = rpc_word(wire);
		r.capacity = rpc_word(wire + 4);
		if (r.capacity == 0 || r.bytes > r.capacity)
			return EPROTO;
		r.region = wire[8];
		r.alignment = wire[9] < 12 ? CIXVPU_FW_PAGE_SIZE :
		    (UINT32_C(1) << wire[9]);
		break;
	case CIXVPU_RPC_MEM_RESIZE:
	case CIXVPU_RPC_MEM_FREE:
		if (size != (call == CIXVPU_RPC_MEM_RESIZE ? 8U : 4U))
			return EPROTO;
		r.address = rpc_word(wire);
		if (r.address < UINT32_C(0x20000000) ||
		    r.address >= UINT32_C(0xf0000000) ||
		    r.address % CIXVPU_FW_PAGE_SIZE != 0)
			return EPROTO;
		if (call == CIXVPU_RPC_MEM_RESIZE)
			r.bytes = rpc_word(wire + 4);
		break;
	default:
		return ENOTSUP;
	}
	*out = r;
	return 0;
}

/* The caller supplies a free, contiguous subrange of its own address space. */
int
cixvpu_rpc_fit(const struct cixvpu_rpc_reservation *space,
    const struct cixvpu_rpc_request *r, uint32_t minimum,
    struct cixvpu_rpc_extent *out)
{
	uint64_t base, limit, reserved;
	uint32_t low, high;

	if (space == NULL || r == NULL || out == NULL ||
	    r->call != CIXVPU_RPC_MEM_ALLOC ||
	    r->region > 1 || r->bytes > r->capacity || r->capacity == 0 ||
	    r->alignment < CIXVPU_FW_PAGE_SIZE ||
	    (r->alignment & (r->alignment - 1)) != 0 ||
	    space->base % CIXVPU_FW_PAGE_SIZE != 0 ||
	    space->bytes % CIXVPU_FW_PAGE_SIZE != 0)
		return EINVAL;
	low = r->region == 0 ? UINT32_C(0x20000000) : UINT32_C(0x70000000);
	high = r->region == 0 ? UINT32_C(0x70000000) : UINT32_C(0xf0000000);
	limit = (uint64_t)space->base + space->bytes;
	if (space->base < low || limit > high)
		return EINVAL;
	base = rpc_align(minimum > space->base ? minimum : space->base,
	    r->alignment);
	reserved = rpc_align(r->capacity, CIXVPU_FW_PAGE_SIZE);
	if (base + reserved > limit)
		return ENOSPC;
	*out = (struct cixvpu_rpc_extent){
		.address = (uint32_t)base,
		.committed = (uint32_t)rpc_align(r->bytes, CIXVPU_FW_PAGE_SIZE),
		.reserved = (uint32_t)reserved
	};
	return 0;
}

int
cixvpu_rpc_resize_extent(const struct cixvpu_rpc_extent *extent,
    const struct cixvpu_rpc_request *r, uint32_t *committed)
{
	uint64_t rounded;

	if (extent == NULL || r == NULL || committed == NULL ||
	    r->call != CIXVPU_RPC_MEM_RESIZE ||
	    r->address != extent->address)
		return EINVAL;
	rounded = rpc_align(r->bytes, CIXVPU_FW_PAGE_SIZE);
	if (rounded > extent->reserved)
		return ENOSPC;
	*committed = (uint32_t)rounded;
	return 0;
}

/* All products and rounded spans are checked before narrowing to uint32_t. */
static int
cixvpu_fw_slots(const struct cixvpu_fw_slot_request *r, uint32_t enabled,
    struct cixvpu_fw_slot_span spans[3])
{
	uint64_t bytes[3];
	unsigned int i;

	if (enabled > 1)
		return EINVAL;
	if (enabled == 0) {
		if (r->width != 0 || r->height != 0 || r->stride_y != 0 ||
		    r->stride_uv != 0 || r->bitstream_bytes != 0)
			return EINVAL;
		for (i = 0; i < 3; i++)
			spans[i] = (struct cixvpu_fw_slot_span){ 0 };
		return 0;
	}
	if (r->width == 0 || r->height == 0 || r->width > 65535 ||
	    r->height > 65535 || (r->width & 1) != 0 ||
	    (r->height & 1) != 0 || r->stride_y < r->width ||
	    r->stride_uv < r->width || r->stride_y > INT32_MAX ||
	    r->stride_uv > INT32_MAX || r->bitstream_bytes == 0)
		return EINVAL;
	bytes[0] = (uint64_t)r->stride_y * r->height;
	bytes[1] = (uint64_t)r->stride_uv * (r->height / 2);
	bytes[2] = r->bitstream_bytes;
	for (i = 0; i < 3; i++) {
		uint64_t rounded;

		rounded = (bytes[i] + CIXVPU_FW_PAGE_SIZE - 1) /
		    CIXVPU_FW_PAGE_SIZE * CIXVPU_FW_PAGE_SIZE;
		if (rounded > PLAN_LEAF_BYTES)
			return E2BIG;
		spans[i] = (struct cixvpu_fw_slot_span){ 0, (uint32_t)bytes[i],
		    (uint32_t)rounded, 0,
		    (uint32_t)(rounded / CIXVPU_FW_PAGE_SIZE) };
	}
	if ((uint64_t)spans[0].rounded_bytes + spans[1].rounded_bytes >
	    (uint64_t)PLAN_FRAME_LEAVES * PLAN_LEAF_BYTES)
		return E2BIG;
	spans[0].address = CIXVPU_FW_PLAN_FRAME_ADDRESS;
	spans[1].address = spans[0].address + spans[0].rounded_bytes;
	spans[2].address = CIXVPU_FW_PLAN_BITSTREAM_ADDRESS;
	return 0;
}

/* Spans have passed the per-plane bounds; disabled slots produce zero leaves. */
static uint32_t
cixvpu_fw_frame_leaves(const struct cixvpu_fw_slot_span spans[3])
{
	uint32_t pages = spans[0].pages + spans[1].pages;

	return (pages + CIXVPU_MMU_ENTRIES - 1) / CIXVPU_MMU_ENTRIES;
}

_Static_assert(CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_SIZE % CIXVPU_FW_PAGE_SIZE == 0 &&
    CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE % CIXVPU_FW_PAGE_SIZE == 0 &&
    CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE >= CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_SIZE &&
    CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE <= CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY &&
    CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES <= 1024,
    "closed RPC backing must fit one leaf and the logical reserve");

_Static_assert(CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS ==
    CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS + CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY &&
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS % (UINT32_C(1) << 22) == 0 &&
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE ==
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES * CIXVPU_FW_PAGE_SIZE &&
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS +
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE <= UINT32_C(0x70000000),
    "second object must follow the first reserve inside the v3 protected VA");

_Static_assert(CIXVPU_FW_PLAN_FRAME_RPC_ADDRESS % CIXVPU_FW_PAGE_SIZE == 0 &&
    CIXVPU_FW_PLAN_FRAME_RPC_SIZE <= CIXVPU_FW_PLAN_FRAME_RPC_CAPACITY &&
    CIXVPU_FW_PLAN_FRAME_RPC_CAPACITY <= PLAN_LEAF_BYTES -
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE &&
    CIXVPU_FW_PLAN_FRAME_RPC_AUX_SIZE <= CIXVPU_FW_PLAN_FRAME_RPC_AUX_CAPACITY &&
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_ADDRESS % CIXVPU_FW_PAGE_SIZE == 0 &&
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_SIZE <= CIXVPU_FW_PLAN_FRAME_RPC_THIRD_CAPACITY &&
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_CAPACITY % CIXVPU_FW_PAGE_SIZE == 0 &&
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_ADDRESS +
    CIXVPU_FW_PLAN_FRAME_RPC_THIRD_INSTANCES * CIXVPU_FW_PLAN_FRAME_RPC_THIRD_CAPACITY <=
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS + PLAN_LEAF_BYTES &&
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS + PLAN_LEAF_BYTES <=
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS,
    "frame RPC reserve must fit the second RPC leaf before the bitstream");

const struct cixvpu_fw_rpc_object cixvpu_fw_frame_rpc_objects[CIXVPU_FW_FRAME_RPC_COUNT] = {
	{ CIXVPU_FW_PLAN_FRAME_RPC_SIZE, CIXVPU_FW_PLAN_FRAME_RPC_CAPACITY,
	  CIXVPU_FW_PLAN_FRAME_RPC_ADDRESS, 1 },
	{ CIXVPU_FW_PLAN_FRAME_RPC_AUX_SIZE, CIXVPU_FW_PLAN_FRAME_RPC_AUX_CAPACITY,
	  CIXVPU_FW_PLAN_FRAME_RPC_AUX_ADDRESS, 1 },
	{ CIXVPU_FW_PLAN_FRAME_RPC_THIRD_SIZE, CIXVPU_FW_PLAN_FRAME_RPC_THIRD_CAPACITY,
	  CIXVPU_FW_PLAN_FRAME_RPC_THIRD_ADDRESS, CIXVPU_FW_PLAN_FRAME_RPC_THIRD_INSTANCES }
};

_Static_assert(CIXVPU_FW_PLAN_FRAME_ADDRESS % PLAN_LEAF_BYTES == 0 &&
    CIXVPU_FW_PLAN_FRAME_ADDRESS >= UINT32_C(0x70000000) &&
    CIXVPU_FW_PLAN_FRAME_ADDRESS < UINT32_C(0xf0000000) &&
    PLAN_FRAME_LEAVES * PLAN_LEAF_BYTES <=
    UINT32_C(0xf0000000) - CIXVPU_FW_PLAN_FRAME_ADDRESS &&
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS % PLAN_LEAF_BYTES == 0 &&
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS >=
    CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS + CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY &&
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS >=
    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS + CIXVPU_FW_PLAN_BOOT_RPC_SECOND_SIZE &&
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS < UINT32_C(0x70000000) &&
    PLAN_LEAF_BYTES <= UINT32_C(0x70000000) - CIXVPU_FW_PLAN_BITSTREAM_ADDRESS,
    "closed slot leaves must fit their apertures and exclude both RPC objects");

_Static_assert(CIXVPU_FW_PLAN_OUTBUF_ADDRESS ==
    CIXVPU_FW_PLAN_FRAME_ADDRESS + PLAN_FRAME_LEAVES * PLAN_LEAF_BYTES &&
    CIXVPU_FW_PLAN_OUTBUF_ADDRESS % PLAN_LEAF_BYTES == 0 &&
    CIXVPU_FW_PLAN_OUTBUF_PAGES <= CIXVPU_MMU_ENTRIES &&
    CIXVPU_FW_PLAN_OUTBUF_ADDRESS + PLAN_LEAF_BYTES <= UINT32_C(0xf0000000),
    "OUTBUF work arena occupies its own leaf inside the frame aperture");

_Static_assert(CIXVPU_FW_PROTECTED_WORK_BASE % PLAN_LEAF_BYTES == 0 &&
    CIXVPU_FW_PROTECTED_WORK_BASE >=
    CIXVPU_FW_PLAN_BITSTREAM_ADDRESS + PLAN_LEAF_BYTES &&
    CIXVPU_FW_PROTECTED_WORK_BASE +
    CIXVPU_FW_SESSION_MAX_PAGES * CIXVPU_FW_PAGE_SIZE <= UINT32_C(0x70000000) &&
    CIXVPU_FW_PLAN_OUTBUF_ADDRESS +
    CIXVPU_FW_SESSION_MAX_PAGES * CIXVPU_FW_PAGE_SIZE <= UINT32_C(0xf0000000),
    "general scratch memory stays in its own firmware region");

static uint32_t
work_leaves(uint32_t pages)
{
	return pages != 0 ? 1 + (pages - 1) / CIXVPU_MMU_ENTRIES : 0;
}

static uint32_t
boot_backing_pages(uint32_t protected_pages)
{
	return protected_pages != 0 ? CIXVPU_FW_SESSION_BOOT_RPC_PAGES :
	    CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES;
}

_Static_assert(CIXVPU_FW_SESSION_BOOT_RPC_PAGES <=
    CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY / CIXVPU_FW_PAGE_SIZE,
    "mapped boot object exceeds its virtual reservation");

/* Recheck metadata on every public call, before any bitmap or index use. */
static int
cixvpu_fw_plan_check(const struct cixvpu_fw_info *info, unsigned int cores,
    uint32_t boot_rpc, uint32_t slots_enabled, uint32_t protected_pages,
    uint32_t outbuf_pages, const struct cixvpu_fw_slot_request *slots,
    struct cixvpu_fw_plan *checked)
{
	struct cixvpu_fw_slot_span spans[3];
	uint32_t text_pages, shared_pages, bss_end, first, private_pages = 0;
	uint32_t i, frame_rpc_pages, frame_tables, page_limit;
	uint64_t backing, mappings;
	int error;

	error = cixvpu_fw_slots(slots, slots_enabled, spans);
	if (error != 0)
		return error;
	if ((protected_pages != 0 && outbuf_pages == 0) ||
	    (outbuf_pages != 0 && slots_enabled != 1) ||
	    (protected_pages == 0 && outbuf_pages != 0 &&
	    outbuf_pages != CIXVPU_FW_PLAN_OUTBUF_PAGES))
		return EINVAL;
	if (slots_enabled != 0 && boot_rpc != 1)
		return EINVAL;
	if (boot_rpc > 1 || (boot_rpc != 0 &&
	    (info->minor != 5 || (cores != 1 &&
	    !(cores == 2 && protected_pages != 0 && slots_enabled == 1)))))
		return EINVAL;
	if (cores == 0 || cores > CIXVPU_FW_PLAN_MAX_CORES || info->major != 3 ||
	    info->text_size < CIXVPU_FW_HEADER_SIZE ||
	    info->text_size > CIXVPU_FW_REGION_SIZE)
		return EINVAL;
	text_pages = (info->text_size - 1) / CIXVPU_FW_PAGE_SIZE + 1;
	if (info->text_pages != text_pages ||
	    info->bss_pages > CIXVPU_FW_BITMAP_WORDS * 32 ||
	    info->bss_address % CIXVPU_FW_PAGE_SIZE != 0 ||
	    info->bss_address < CIXVPU_FW_PAGE_SIZE ||
	    info->bss_address > CIXVPU_FW_REGION_SIZE ||
	    text_pages > (CIXVPU_FW_REGION_SIZE - CIXVPU_FW_PAGE_SIZE) /
	    CIXVPU_FW_PAGE_SIZE ||
	    text_pages > (info->bss_address - CIXVPU_FW_PAGE_SIZE) /
	    CIXVPU_FW_PAGE_SIZE ||
	    info->bss_pages > (CIXVPU_FW_REGION_SIZE - info->bss_address) /
	    CIXVPU_FW_PAGE_SIZE)
		return EINVAL;
	bss_end = info->bss_address + info->bss_pages * CIXVPU_FW_PAGE_SIZE;
	if (info->shared_address % CIXVPU_FW_PAGE_SIZE != 0 ||
	    info->shared_address < info->bss_address ||
	    info->shared_address > bss_end ||
	    info->shared_size > bss_end - info->shared_address)
		return EINVAL;
	shared_pages = info->shared_size == 0 ? 0 :
	    (info->shared_size - 1) / CIXVPU_FW_PAGE_SIZE + 1;
	if (info->shared_pages != shared_pages ||
	    shared_pages > (bss_end - info->shared_address) /
	    CIXVPU_FW_PAGE_SIZE)
		return EINVAL;
	first = (info->shared_address - info->bss_address) / CIXVPU_FW_PAGE_SIZE;
	for (i = 0; i < info->bss_pages; i++) {
		if (i >= first && i - first < shared_pages)
			continue;
		if ((info->bitmap[i / 32] & (UINT32_C(1) << (i % 32))) != 0)
			private_pages++;
	}
	if (info->private_pages != private_pages)
		return EINVAL;
	/* All operands are bounded above. Wide sums also enforce the quota. */
	backing = (uint64_t)text_pages + (uint64_t)cores * private_pages +
	    shared_pages + PLAN_COMMON_PAGES + PLAN_PRINT_PAGES + cores + 2;
	mappings = (uint64_t)cores * (text_pages + private_pages + shared_pages) +
	    PLAN_COMMON_PAGES + PLAN_PRINT_PAGES;
	uint32_t boot_pages = boot_backing_pages(protected_pages);
	uint32_t boot_tables = boot_rpc * (work_leaves(boot_pages) + 1);
	mappings += (uint64_t)boot_rpc * (boot_pages +
	    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES);
	backing += (uint64_t)boot_rpc * (boot_pages +
	    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES) + boot_tables;
	for (i = 0; i < 3; i++) {
		backing += spans[i].pages;
		mappings += spans[i].pages;
	}
	frame_rpc_pages = protected_pages != 0 ? protected_pages :
	    slots_enabled * CIXVPU_FW_PLAN_FRAME_RPC_PAGES;
	frame_tables = slots_enabled + cixvpu_fw_frame_leaves(spans) +
	    work_leaves(protected_pages) + work_leaves(outbuf_pages);
	page_limit = protected_pages != 0 ? CIXVPU_FW_SESSION_MAX_PAGES :
	    CIXVPU_FW_PLAN_MAX_PAGES;
	mappings += (uint64_t)frame_rpc_pages + outbuf_pages;
	backing += (uint64_t)frame_rpc_pages + outbuf_pages + frame_tables;
	if (backing > page_limit || mappings > UINT32_MAX)
		return E2BIG;
	checked->protected_pages = protected_pages;
	checked->tables = cores + 2 + boot_tables + frame_tables;
	checked->info = *info;
	checked->cores = cores;
	checked->boot_rpc = boot_rpc;
	checked->backing_pages = (uint32_t)backing;
	checked->mappings = (uint32_t)mappings;
	checked->slots_enabled = slots_enabled;
	checked->outbuf_pages = outbuf_pages;
	checked->slots = *slots;
	return 0;
}

static int
cixvpu_fw_plan_validate(const struct cixvpu_fw_plan *plan)
{
	struct cixvpu_fw_plan checked;
	int error;

	if (plan == NULL)
		return EINVAL;
	error = cixvpu_fw_plan_check(&plan->info, plan->cores, plan->boot_rpc,
	    plan->slots_enabled, plan->protected_pages, plan->outbuf_pages,
	    &plan->slots, &checked);
	if (error != 0)
		return error;
	if (plan->backing_pages != checked.backing_pages ||
	    plan->mappings != checked.mappings || plan->tables != checked.tables)
		return EINVAL;
	return 0;
}

static int
cixvpu_fw_plan_build_profile(const void *image, size_t size,
    unsigned int cores, uint32_t boot_rpc, uint32_t protected_pages,
    uint32_t outbuf_pages, const struct cixvpu_fw_slot_request *slots,
    struct cixvpu_fw_plan *out)
{
	const struct cixvpu_fw_slot_request empty = { 0 };
	struct cixvpu_fw_info info;
	struct cixvpu_fw_plan checked;
	int error;

	if (out == NULL || cixvpu_fw_parse(image, size, &info) != CIXVPU_FW_OK)
		return EINVAL;
	error = cixvpu_fw_plan_check(&info, cores, boot_rpc, slots != NULL,
	    protected_pages, outbuf_pages, slots != NULL ? slots : &empty, &checked);
	if (error != 0)
		return error;
	*out = checked;
	return 0;
}

int
cixvpu_fw_plan_build(const void *image, size_t size, unsigned int cores,
    struct cixvpu_fw_plan *out)
{

	return cixvpu_fw_plan_build_profile(image, size, cores, 0, 0, 0, NULL, out);
}

int
cixvpu_fw_plan_build_boot_rpc(const void *image, size_t size, unsigned int cores,
    struct cixvpu_fw_plan *out)
{

	return cixvpu_fw_plan_build_profile(image, size, cores, 1, 0, 0, NULL, out);
}

static int
cixvpu_fw_plan_overlap(const void *a, size_t as, const void *b, size_t bs)
{
	uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;

	return x <= y ? y - x < as : x - y < bs;
}

static int
cixvpu_fw_plan_build_slots(const void *image, size_t size,
    unsigned int cores, const struct cixvpu_fw_slot_request *request,
    uint32_t protected_pages, uint32_t outbuf_pages, struct cixvpu_fw_plan *out)
{

	if (image == NULL || request == NULL || out == NULL ||
	    CIXVPU_FW_HEADER_SIZE > UINTPTR_MAX - (uintptr_t)image ||
	    sizeof(*request) > UINTPTR_MAX - (uintptr_t)request ||
	    sizeof(*out) > UINTPTR_MAX - (uintptr_t)out ||
	    cixvpu_fw_plan_overlap(out, sizeof(*out), image,
	    CIXVPU_FW_HEADER_SIZE) ||
	    cixvpu_fw_plan_overlap(out, sizeof(*out), request, sizeof(*request)))
		return EINVAL;
	return cixvpu_fw_plan_build_profile(image, size, cores, 1, protected_pages, outbuf_pages,
	    request, out);
}

int
cixvpu_fw_plan_build_frame_slots(const void *image, size_t size,
    unsigned int cores, const struct cixvpu_fw_slot_request *request,
    struct cixvpu_fw_plan *out)
{
	return cixvpu_fw_plan_build_slots(image, size, cores, request, 0, 0, out);
}

int
cixvpu_fw_plan_build_frame_probe(const void *image, size_t size,
    unsigned int cores, const struct cixvpu_fw_slot_request *request,
    struct cixvpu_fw_plan *out)
{
	return cixvpu_fw_plan_build_slots(image, size, cores, request,
	    0, CIXVPU_FW_PLAN_OUTBUF_PAGES, out);
}

int
cixvpu_fw_plan_build_frame_session(const void *image, size_t size,
    unsigned int cores, const struct cixvpu_fw_slot_request *request,
    uint32_t protected_pages, uint32_t outbuf_pages, struct cixvpu_fw_plan *out)
{
	if (protected_pages == 0 || outbuf_pages == 0)
		return EINVAL;
	return cixvpu_fw_plan_build_slots(image, size, cores, request,
	    protected_pages, outbuf_pages, out);
}

int
cixvpu_fw_plan_slot(const struct cixvpu_fw_plan *plan, unsigned int id,
    struct cixvpu_fw_slot_span *out)
{
	struct cixvpu_fw_slot_span spans[3];
	uint32_t first;
	unsigned int i;
	int error;

	if (plan == NULL || out == NULL ||
	    sizeof(*out) > UINTPTR_MAX - (uintptr_t)out ||
	    sizeof(*plan) > UINTPTR_MAX - (uintptr_t)plan ||
	    cixvpu_fw_plan_overlap(plan, sizeof(*plan), out, sizeof(*out)))
		return EINVAL;
	error = cixvpu_fw_plan_validate(plan);
	if (error != 0)
		return error;
	if (plan->slots_enabled == 0)
		return ENOTSUP;
	if (id > CIXVPU_FW_SLOT_BITSTREAM)
		return ERANGE;
	(void)cixvpu_fw_slots(&plan->slots, plan->slots_enabled, spans);
	first = plan->info.text_pages + plan->cores * plan->info.private_pages +
	    plan->info.shared_pages + PLAN_COMMON_PAGES + PLAN_PRINT_PAGES +
	    boot_backing_pages(plan->protected_pages) +
	    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES;
	for (i = 0; i < id; i++)
		first += spans[i].pages;
	spans[id].first_backing = first;
	*out = spans[id];
	return 0;
}

/* Called only after validation and an index bound check. */
static void
cixvpu_fw_plan_page_get(const struct cixvpu_fw_plan *plan, uint32_t index,
    struct cixvpu_fw_plan_page *out)
{
	const struct cixvpu_fw_info *info = &plan->info;
	struct cixvpu_fw_plan_page page = { 0 };
	struct cixvpu_fw_slot_span spans[3];
	uint32_t shared, common, print, rpc, second, slots, frame_rpc, root;

	const uint32_t second_leaf = plan->cores + 1 +
	    work_leaves(boot_backing_pages(plan->protected_pages));

	shared = info->text_pages + plan->cores * info->private_pages;
	common = shared + info->shared_pages;
	print = common + PLAN_COMMON_PAGES;
	rpc = print + PLAN_PRINT_PAGES;
	second = rpc + plan->boot_rpc * boot_backing_pages(plan->protected_pages);
	slots = second + plan->boot_rpc * CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES;
	(void)cixvpu_fw_slots(&plan->slots, plan->slots_enabled, spans);
	frame_rpc = slots + spans[0].pages + spans[1].pages + spans[2].pages;
	root = plan->backing_pages - plan->tables;
	page.backing_index = index;
	page.core = CIXVPU_FW_PLAN_NO_CORE;
	page.attribute = CIXVPU_MMU_PRIVATE;
	page.permission = CIXVPU_MMU_WRITE;
	if (index < info->text_pages) {
		page.role = CIXVPU_FW_PLAN_TEXT;
		page.ordinal = index;
		page.image_offset = index * CIXVPU_FW_PAGE_SIZE;
		page.image_bytes = info->text_size - page.image_offset;
		if (page.image_bytes > CIXVPU_FW_PAGE_SIZE)
			page.image_bytes = CIXVPU_FW_PAGE_SIZE;
		page.permission = CIXVPU_MMU_EXECUTE;
	} else if (index < shared) {
		page.role = CIXVPU_FW_PLAN_PRIVATE;
		page.core = (index - info->text_pages) / info->private_pages;
		page.ordinal = (index - info->text_pages) % info->private_pages;
	} else if (index < common) {
		page.role = CIXVPU_FW_PLAN_SHARED;
		page.ordinal = index - shared;
	} else if (index < print) {
		page.role = (enum cixvpu_fw_plan_role)
		    (CIXVPU_FW_PLAN_MSG_HOST + index - common);
		page.attribute = CIXVPU_MMU_COHERENT;
	} else if (index < rpc) {
		page.role = CIXVPU_FW_PLAN_PRINT;
		page.ordinal = index - print;
		page.attribute = CIXVPU_MMU_SHARED_RW;
	} else if (index < second) {
		page.role = CIXVPU_FW_PLAN_RPC_DATA;
		page.ordinal = index - rpc;
		page.attribute = CIXVPU_MMU_SHARED_RW;
	} else if (index < slots) {
		page.role = CIXVPU_FW_PLAN_RPC_SECOND_DATA;
		page.ordinal = index - second;
		page.attribute = CIXVPU_MMU_SHARED_RW;
	} else if (index < frame_rpc) {
		uint32_t local, i;

		local = index - slots;
		for (i = 0; i < 2 && local >= spans[i].pages; i++)
			local -= spans[i].pages;
		page.role = i == 0 ? CIXVPU_FW_PLAN_FRAME_Y :
		    i == 1 ? CIXVPU_FW_PLAN_FRAME_UV : CIXVPU_FW_PLAN_BITSTREAM;
		page.ordinal = local;
		page.attribute = CIXVPU_MMU_SHARED_RW;
	} else if (index < root) {
		page.role = CIXVPU_FW_PLAN_FRAME_RPC_DATA;
		page.ordinal = index - frame_rpc;
		page.attribute = CIXVPU_MMU_SHARED_RW;
	} else if (index == root) {
		page.role = CIXVPU_FW_PLAN_ROOT;
	} else {
		page.role = CIXVPU_FW_PLAN_LEAF;
		page.ordinal = index - root - 1;
		page.permission = CIXVPU_MMU_READ;
		if (page.ordinal < plan->cores) {
			page.core = page.ordinal;
			page.leaf_address = page.core * PLAN_CORE_STRIDE;
		} else if (page.ordinal == plan->cores) {
			page.leaf_address = PLAN_COMMON_LEAF;
		} else if (page.ordinal < second_leaf) {
			page.leaf_address = CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS +
			    (page.ordinal - plan->cores - 1) * PLAN_LEAF_BYTES;
		} else if (page.ordinal == second_leaf) {
			page.leaf_address = CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS;
		} else if (page.ordinal - second_leaf - 1 <
		    cixvpu_fw_frame_leaves(spans)) {
			page.leaf_address = CIXVPU_FW_PLAN_FRAME_ADDRESS +
			    (page.ordinal - second_leaf - 1) * PLAN_LEAF_BYTES;
		} else if (page.ordinal == second_leaf + 1 + cixvpu_fw_frame_leaves(spans)) {
			page.leaf_address = CIXVPU_FW_PLAN_BITSTREAM_ADDRESS;
		} else {
			uint32_t work_leaf = page.ordinal - (second_leaf + 2 +
			    cixvpu_fw_frame_leaves(spans));
			uint32_t protected_leaves =
			    work_leaves(plan->protected_pages);

			page.leaf_address = work_leaf < protected_leaves ?
			    CIXVPU_FW_PROTECTED_WORK_BASE + work_leaf * PLAN_LEAF_BYTES :
			    CIXVPU_FW_PLAN_OUTBUF_ADDRESS +
			    (work_leaf - protected_leaves) * PLAN_LEAF_BYTES;
		}
	}
	*out = page;
}

int
cixvpu_fw_plan_page(const struct cixvpu_fw_plan *plan, unsigned int index,
    struct cixvpu_fw_plan_page *out)
{
	int error;

	if (out == NULL)
		return EINVAL;
	error = cixvpu_fw_plan_validate(plan);
	if (error != 0)
		return error;
	if (index >= plan->backing_pages)
		return ERANGE;
	cixvpu_fw_plan_page_get(plan, index, out);
	return 0;
}

int
cixvpu_fw_plan_mapping(const struct cixvpu_fw_plan *plan, unsigned int index,
    struct cixvpu_fw_plan_mapping *out)
{
	struct cixvpu_fw_plan_mapping map = { 0 };
	struct cixvpu_fw_plan_page page;
	struct cixvpu_fw_slot_span spans[3];
	const struct cixvpu_fw_info *info;
	uint32_t per_core, core_maps, first_leaf, shared, first, core, local;
	uint32_t boot_pages, second_leaf;
	uint32_t i, protected_data, private_index = 0;
	int error;

	if (out == NULL)
		return EINVAL;
	error = cixvpu_fw_plan_validate(plan);
	if (error != 0)
		return error;
	if (index >= plan->mappings)
		return ERANGE;
	info = &plan->info;
	per_core = info->text_pages + info->private_pages + info->shared_pages;
	core_maps = per_core * plan->cores;
	(void)cixvpu_fw_slots(&plan->slots, plan->slots_enabled, spans);
	first_leaf = plan->backing_pages - plan->tables + 1;
	boot_pages = boot_backing_pages(plan->protected_pages);
	second_leaf = first_leaf + plan->cores + 1 + work_leaves(boot_pages);
	shared = info->text_pages + plan->cores * info->private_pages;
	first = core_maps + PLAN_COMMON_PAGES + PLAN_PRINT_PAGES +
	    plan->boot_rpc * (boot_pages +
	    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES);
	if (plan->slots_enabled != 0 && index >= first) {
		local = index - first;
		for (i = 0; i < 3 && local >= spans[i].pages; i++)
			local -= spans[i].pages;
		map.backing_index = shared + info->shared_pages +
		    PLAN_COMMON_PAGES + PLAN_PRINT_PAGES +
		    boot_pages +
		    CIXVPU_FW_PLAN_BOOT_RPC_SECOND_PAGES + index - first;
		protected_data = plan->protected_pages != 0 ?
		    plan->protected_pages : CIXVPU_FW_PLAN_FRAME_RPC_PAGES;
		if (i == 3 && (plan->protected_pages != 0 ||
		    local >= protected_data)) {
			uint32_t first_output_leaf = plan->backing_pages -
			    work_leaves(plan->outbuf_pages);
			uint32_t index_in_region, first_work_leaf, base;

			if (local < protected_data) {
				index_in_region = local;
				first_work_leaf = first_output_leaf -
				    work_leaves(plan->protected_pages);
				base = CIXVPU_FW_PROTECTED_WORK_BASE;
			} else {
				index_in_region = local - protected_data;
				first_work_leaf = first_output_leaf;
				base = CIXVPU_FW_PLAN_OUTBUF_ADDRESS;
			}
			map.address = base + index_in_region * CIXVPU_FW_PAGE_SIZE;
			map.leaf_backing_index = first_work_leaf +
			    index_in_region / CIXVPU_MMU_ENTRIES;
			goto ready;
		}
		if (i == 3) {
			const struct cixvpu_fw_rpc_object *object;
			uint32_t pages, instance;
			unsigned int object_index;

			for (object_index = 0; object_index < CIXVPU_FW_FRAME_RPC_COUNT; object_index++) {
				object = &cixvpu_fw_frame_rpc_objects[object_index];
				pages = CIXVPU_FW_PLAN_RPC_PAGE_COUNT(object->size);
				if (local < pages * object->instances)
					break;
				local -= pages * object->instances;
			}
			if (object_index == CIXVPU_FW_FRAME_RPC_COUNT)
				return EINVAL;
			instance = local / pages;
			map.address = cixvpu_fw_rpc_address(object, instance) +
			    (local % pages) * CIXVPU_FW_PAGE_SIZE;
			map.leaf_backing_index = second_leaf;
			goto ready;
		}
		map.address = spans[i].address + local * CIXVPU_FW_PAGE_SIZE;
		map.leaf_backing_index = second_leaf + 1 +
		    (i == 2 ? cixvpu_fw_frame_leaves(spans) :
		    (map.address - CIXVPU_FW_PLAN_FRAME_ADDRESS) / PLAN_LEAF_BYTES);
		goto ready;
	}
	if (index >= core_maps + PLAN_COMMON_PAGES + PLAN_PRINT_PAGES) {
		local = index - core_maps - PLAN_COMMON_PAGES - PLAN_PRINT_PAGES;
		map.backing_index = shared + info->shared_pages +
		    PLAN_COMMON_PAGES + PLAN_PRINT_PAGES + local;
		map.leaf_backing_index = first_leaf + plan->cores + 1;
		if (local < boot_pages) {
			map.leaf_backing_index += local / CIXVPU_MMU_ENTRIES;
			map.address = CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS +
			    local * CIXVPU_FW_PAGE_SIZE;
		} else {
			map.leaf_backing_index = second_leaf;
			map.address = CIXVPU_FW_PLAN_BOOT_RPC_SECOND_ADDRESS +
			    (local - boot_pages) *
			    CIXVPU_FW_PAGE_SIZE;
		}
		goto ready;
	}
	if (index >= core_maps) {
		local = index - core_maps;
		map.backing_index = shared + info->shared_pages + local;
		map.leaf_backing_index = first_leaf + plan->cores;
		map.address = local < PLAN_COMMON_PAGES ?
		    PLAN_COMMON_BASE + local * CIXVPU_FW_PAGE_SIZE :
		    PLAN_PRINT_BASE + (local - PLAN_COMMON_PAGES) *
		    CIXVPU_FW_PAGE_SIZE;
		goto ready;
	}
	core = index / per_core;
	local = index % per_core;
	map.leaf_backing_index = first_leaf + core;
	if (local < info->text_pages) {
		map.backing_index = local;
		map.address = core * PLAN_CORE_STRIDE + CIXVPU_FW_PAGE_SIZE +
		    local * CIXVPU_FW_PAGE_SIZE;
		goto ready;
	}
	local -= info->text_pages;
	first = (info->shared_address - info->bss_address) / CIXVPU_FW_PAGE_SIZE;
	for (i = 0; i < info->bss_pages; i++) {
		if (i >= first && i - first < info->shared_pages) {
			map.backing_index = shared + i - first;
		} else if ((info->bitmap[i / 32] &
		    (UINT32_C(1) << (i % 32))) != 0) {
			map.backing_index = info->text_pages +
			    core * info->private_pages + private_index++;
		} else {
			continue;
		}
		if (local == 0) {
			map.address = core * PLAN_CORE_STRIDE + info->bss_address +
			    i * CIXVPU_FW_PAGE_SIZE;
			goto ready;
		}
		local--;
	}
	return EINVAL;
ready:
	cixvpu_fw_plan_page_get(plan, map.backing_index, &page);
	map.role = page.role;
	map.attribute = page.attribute;
	map.permission = page.permission;
	*out = map;
	return 0;
}
