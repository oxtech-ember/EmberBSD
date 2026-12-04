/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. AI-assisted real-source tests. */
/* This contract uses no firmware blob, allocator, MMIO or VPU device. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cixvpu_fw_plan.h"

static unsigned int checks;

#define CHECK(c) do { \
    checks++; \
    if (!(c)) { \
        fprintf(stderr, "FAIL line %u: %s\n", (unsigned int)__LINE__, #c); \
        exit(1); \
    } \
} while (0)

static void
put32(uint8_t *p, uint32_t n)
{

    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
    p[2] = (uint8_t)(n >> 16);
    p[3] = (uint8_t)(n >> 24);
}

/* Logical image extent is larger; the actual parser reads only this header. */
static void
fixture(uint8_t *p)
{

    memset(p, 0, CIXVPU_FW_HEADER_SIZE);
    p[4] = 5;
    p[5] = 3;
    p[6] = 8;
    p[7] = 8;
    put32(p + 96, 4097);       /* Two text pages, last has one byte. */
    put32(p + 100, 0x8000);
    put32(p + 104, 6);
    put32(p + 108, 0x23);      /* Private BSS0,1,5. BSS2,3 shared;4 hole. */
    put32(p + 172, 0xa000);
    put32(p + 176, 4097);
}

static void
build_error(const uint8_t *p, size_t size, unsigned int cores)
{
    struct cixvpu_fw_plan out, before;

    memset(&out, 0xa5, sizeof(out));
    before = out;
    CHECK(cixvpu_fw_plan_build(p, size, cores, &out) != 0);
    CHECK(memcmp(&out, &before, sizeof(out)) == 0);
}

static void
tampered(const struct cixvpu_fw_plan *p)
{
    struct cixvpu_fw_plan_page page, old_page;
    struct cixvpu_fw_plan_mapping map, old_map;

    memset(&page, 0x5a, sizeof(page));
    old_page = page;
    memset(&map, 0xa5, sizeof(map));
    old_map = map;
    CHECK(cixvpu_fw_plan_page(p, 0, &page) != 0);
    CHECK(memcmp(&page, &old_page, sizeof(page)) == 0);
    CHECK(cixvpu_fw_plan_mapping(p, 0, &map) != 0);
    CHECK(memcmp(&map, &old_map, sizeof(map)) == 0);
}

/* Synthetic bus addresses occur only in this software MMU composition test. */
static uint64_t
test_bus(unsigned int backing)
{

    return UINT64_C(0x40000000) + (uint64_t)backing * 4096;
}

static void
compose(const struct cixvpu_fw_plan *plan)
{
    uint8_t root[4096] = { 0 }, leaves[6][4096] = { { 0 } };
    unsigned int references[CIXVPU_FW_PLAN_MAX_PAGES] = { 0 };
    struct cixvpu_fw_plan_page page;
    struct cixvpu_fw_plan_page leaf;
    struct cixvpu_fw_plan_mapping map;
    uint32_t root_owner = UINT32_MAX, first_leaf = UINT32_MAX;
    uint32_t value, encoded, leaf_count = 0, i;

    CHECK(plan->backing_pages <= CIXVPU_FW_PLAN_MAX_PAGES);
    for (i = 0; i < plan->backing_pages; i++) {
        CHECK(cixvpu_fw_plan_page(plan, i, &page) == 0);
        CHECK(page.backing_index == i);
        if (page.role != CIXVPU_FW_PLAN_TEXT)
            CHECK(page.image_offset == 0 && page.image_bytes == 0);
        if (page.role == CIXVPU_FW_PLAN_ROOT) {
            CHECK(root_owner == UINT32_MAX);
            root_owner = i;
            CHECK(page.attribute == CIXVPU_MMU_PRIVATE &&
                page.permission == CIXVPU_MMU_WRITE);
            CHECK(cixvpu_mmu_encode(test_bus(i), page.attribute,
                page.permission, &encoded) == 0);
        } else if (page.role == CIXVPU_FW_PLAN_LEAF) {
            if (first_leaf == UINT32_MAX)
                first_leaf = i;
            CHECK(leaf_count < 6);
            CHECK(cixvpu_mmu_link(root, sizeof(root), page.leaf_address,
                test_bus(i)) == 0);
            CHECK(cixvpu_mmu_lookup(root, sizeof(root),
                page.leaf_address >> 22, &value) == 0);
            CHECK(cixvpu_mmu_encode(test_bus(i), page.attribute,
                page.permission, &encoded) == 0);
            CHECK(value == encoded);
            leaf_count++;
        }
    }
    CHECK(root_owner != UINT32_MAX);
#ifdef CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS
    unsigned int expected_leaves = plan->cores + 1 + 2 * plan->boot_rpc;
#ifdef CIXVPU_FW_PLAN_FRAME_ADDRESS
    expected_leaves += 2 * plan->slots_enabled;
#endif
    CHECK(leaf_count == expected_leaves);
#else
    CHECK(leaf_count == plan->cores + 1);
#endif
    for (i = 0; i < plan->mappings; i++) {
        CHECK(cixvpu_fw_plan_mapping(plan, i, &map) == 0);
        CHECK(map.backing_index < root_owner);
        CHECK(map.leaf_backing_index >= first_leaf);
        CHECK(map.leaf_backing_index - first_leaf < leaf_count);
        CHECK(cixvpu_fw_plan_page(plan, map.leaf_backing_index, &leaf) == 0);
        CHECK((map.address >> 22) == (leaf.leaf_address >> 22));
        CHECK(cixvpu_fw_plan_page(plan, map.backing_index, &page) == 0);
        if (page.role == CIXVPU_FW_PLAN_PRIVATE)
            CHECK(page.core == leaf.core);
        if (leaf.core != CIXVPU_FW_PLAN_NO_CORE)
            CHECK(map.address % 0x01000000 < 0x100000);
        CHECK(map.role == page.role);
        CHECK(map.attribute == page.attribute);
        CHECK(map.permission == page.permission);
        CHECK(cixvpu_mmu_map(leaves[map.leaf_backing_index - first_leaf],
            4096, map.address, test_bus(map.backing_index), map.attribute,
            map.permission) == 0);  /* Duplicate VA fails in the real MMU. */
        references[map.backing_index]++;
    }
#ifdef CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS
    if (plan->boot_rpc) {
        CHECK(plan->cores == 1 && leaf_count == expected_leaves);
        for (i=0;i<128;i++) {
            CHECK(cixvpu_mmu_lookup(leaves[2],4096,i,&value)==0);
            /* The measured resize backing exists before exposure. */
            CHECK(value!=0);
        }
        for (i=128;i<1024;i++) {
            CHECK(cixvpu_mmu_lookup(leaves[2],4096,i,&value)==0);
            CHECK(value==0); /* Tail is invalid, not a dummy physical page. */
        }
        CHECK(cixvpu_mmu_lookup(root,4096,144,&value)==0 && value!=0);
        for (i=0;i<1024;i++) {
            CHECK(cixvpu_mmu_lookup(leaves[3],4096,i,&value)==0);
            CHECK((value != 0) == (i < 4 || (plan->slots_enabled &&
                (i < 9 || i == 428 || i == 444 || i == 450))));
        }
        for (i=129;i<144;i++) {

            CHECK(cixvpu_mmu_lookup(root,4096,i,&value)==0 && value==0);
        }
    }
#endif
    for (i = 0; i < root_owner; i++) {
        CHECK(cixvpu_fw_plan_page(plan, i, &page) == 0);
        CHECK(references[i] == (page.role == CIXVPU_FW_PLAN_TEXT ||
            page.role == CIXVPU_FW_PLAN_SHARED ? plan->cores : 1));
    }
}

#ifdef CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS
#define build_boot_rpc cixvpu_fw_plan_build_boot_rpc
#else
/* Missing API is a runtime RED boundary, not a duplicated planner. */
static int
build_boot_rpc(const void *image, size_t size, unsigned int cores,
    struct cixvpu_fw_plan *out)
{
    (void)image; (void)size; (void)cores; (void)out;
    return ENOTSUP;
}
#endif

static void
boot_rpc_tests(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE];
    struct cixvpu_fw_plan old, plan;

    fixture(image);
    put32(image+96,420736);
    put32(image+100,0x70000);
    put32(image+104,15);
    put32(image+108,0x7fff);
    put32(image+172,0x7f000);
    put32(image+176,0);
    CHECK(cixvpu_fw_plan_build(image,420736,1,&old)==0);
    CHECK(old.backing_pages==256 && old.mappings==253);
    CHECK(build_boot_rpc(image,420736,1,&plan)==0);
    CHECK(plan.backing_pages==390 && plan.mappings==385);
#ifdef CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS
    CHECK(old.boot_rpc==0 && plan.boot_rpc==1);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_ADDRESS==0x20000000);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_SIZE==131072);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_CAPACITY==67108864);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_REGION==0 &&
        CIXVPU_FW_PLAN_BOOT_RPC_LOG2_ALIGNMENT==22 &&
        CIXVPU_FW_PLAN_BOOT_RPC_PAGES==32);
#ifdef CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_PAGES==32);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES==128);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_RESIZE_SIZE==524288);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_INITIAL_PAGES*4096==131072);
    CHECK(CIXVPU_FW_PLAN_BOOT_RPC_BACKING_PAGES*4096==524288);
#else
    CHECK(0); /* The initial ALLOC and measured physical backing are distinct. */
#endif
    struct cixvpu_fw_plan_page before, after;
    struct cixvpu_fw_plan_mapping m, previous;
    /* Existing data records and VAs are byte-for-field equal, before tables. */
    for(unsigned int i=0;i<253;i++) {
        CHECK(cixvpu_fw_plan_page(&old,i,&before)==0);
        CHECK(cixvpu_fw_plan_page(&plan,i,&after)==0);
        CHECK(before.backing_index==after.backing_index && before.role==after.role &&
            before.core==after.core && before.ordinal==after.ordinal &&
            before.image_offset==after.image_offset && before.image_bytes==after.image_bytes &&
            before.attribute==after.attribute && before.permission==after.permission);
        CHECK(cixvpu_fw_plan_mapping(&old,i,&previous)==0);
        CHECK(cixvpu_fw_plan_mapping(&plan,i,&m)==0);
        CHECK(previous.address==m.address && previous.backing_index==m.backing_index &&
            previous.role==m.role && previous.attribute==m.attribute && previous.permission==m.permission);
        CHECK(m.leaf_backing_index==previous.leaf_backing_index+132);
    }
    for(unsigned int i=0;i<128;i++) {
        CHECK(cixvpu_fw_plan_page(&plan,253+i,&after)==0);
        CHECK(after.role==CIXVPU_FW_PLAN_RPC_DATA && after.ordinal==i &&
            after.core==CIXVPU_FW_PLAN_NO_CORE && after.image_bytes==0 && after.image_offset==0 &&
            after.attribute==CIXVPU_MMU_SHARED_RW && after.permission==CIXVPU_MMU_WRITE);
        CHECK(cixvpu_fw_plan_mapping(&plan,253+i,&m)==0);
        CHECK(m.address==0x20000000+i*4096 && m.backing_index==253+i &&
            m.leaf_backing_index==388 && m.role==CIXVPU_FW_PLAN_RPC_DATA &&
            m.attribute==CIXVPU_MMU_SHARED_RW && m.permission==CIXVPU_MMU_WRITE);
    }
    CHECK(cixvpu_fw_plan_page(&old,253,&before)==0 && before.role==CIXVPU_FW_PLAN_ROOT);
    CHECK(cixvpu_fw_plan_page(&plan,385,&after)==0 && after.role==CIXVPU_FW_PLAN_ROOT);
    static const uint32_t leaf_addresses[]={0,0x10000000,0x20000000,0x24000000};
    for(unsigned int i=0;i<4;i++) {
        CHECK(cixvpu_fw_plan_page(&plan,386+i,&after)==0);
        CHECK(after.role==CIXVPU_FW_PLAN_LEAF && after.ordinal==i &&
            after.leaf_address==leaf_addresses[i] && after.attribute==CIXVPU_MMU_PRIVATE &&
            after.permission==CIXVPU_MMU_READ && (i==0 ? after.core==0 : after.core==CIXVPU_FW_PLAN_NO_CORE));
    }
    for (unsigned int i=0;i<4;i++) {
        CHECK(cixvpu_fw_plan_page(&plan,381+i,&after)==0);
        CHECK(after.role!=CIXVPU_FW_PLAN_RPC_DATA &&
            after.role!=CIXVPU_FW_PLAN_ROOT && after.role!=CIXVPU_FW_PLAN_LEAF &&
            after.ordinal==i && after.core==UINT32_MAX &&
            after.attribute==CIXVPU_MMU_SHARED_RW && after.permission==CIXVPU_MMU_WRITE);
        CHECK(cixvpu_fw_plan_mapping(&plan,381+i,&m)==0);
        CHECK(m.address==0x24000000+i*4096 && m.backing_index==381+i &&
            m.leaf_backing_index==389 && m.role==after.role &&
            m.attribute==CIXVPU_MMU_SHARED_RW && m.permission==CIXVPU_MMU_WRITE);
    }
    compose(&plan);

    struct cixvpu_fw_plan bad, canary;
    memset(&canary,0xa5,sizeof(canary));
    unsigned int cores[]={0,2,4,UINT32_MAX};
    for(unsigned int i=0;i<sizeof(cores)/sizeof(cores[0]);i++) {
        bad=canary; CHECK(build_boot_rpc(image,420736,cores[i],&bad)==EINVAL);
        CHECK(memcmp(&bad,&canary,sizeof(bad))==0);
    }
    bad=canary; image[4]=6;
    CHECK(build_boot_rpc(image,420736,1,&bad)==EINVAL && memcmp(&bad,&canary,sizeof(bad))==0);
    CHECK(cixvpu_fw_plan_build(image,420736,1,&bad)==0 && bad.boot_rpc==0);
    image[4]=5;
    bad=canary; CHECK(build_boot_rpc(NULL,420736,1,&bad)==EINVAL);
    CHECK(memcmp(&bad,&canary,sizeof(bad))==0);
    CHECK(build_boot_rpc(image,179,1,&bad)==EINVAL && memcmp(&bad,&canary,sizeof(bad))==0);
    image[5]=4; bad=canary;
    CHECK(build_boot_rpc(image,420736,1,&bad)==EINVAL && memcmp(&bad,&canary,sizeof(bad))==0);
    image[5]=3;
    CHECK(build_boot_rpc(image,420736,1,NULL)==EINVAL);
    CHECK(build_boot_rpc(image,SIZE_MAX,1,&bad)==0 && bad.boot_rpc==1);
    CHECK(cixvpu_fw_plan_page(&plan,390,&after)==ERANGE);
    CHECK(cixvpu_fw_plan_mapping(&plan,385,&m)==ERANGE);
    /* Old 128KiB-only metadata cannot describe the 512KiB backing profile. */
    bad=plan; bad.backing_pages=289; bad.mappings=285; tampered(&bad);
    bad=plan; bad.boot_rpc=2; tampered(&bad);
    bad=plan; bad.boot_rpc=2; bad.backing_pages=322; bad.mappings=317; tampered(&bad);
    bad=plan; bad.boot_rpc=UINT32_MAX; tampered(&bad);
    bad=plan; bad.boot_rpc=0; tampered(&bad);
    bad=old; bad.boot_rpc=1; tampered(&bad);
    bad=plan; bad.cores=2; tampered(&bad);
    bad=plan; bad.info.minor=4; tampered(&bad);
    bad=plan; bad.backing_pages=UINT32_MAX; tampered(&bad);
    bad=plan; bad.mappings=UINT32_MAX; tampered(&bad);
    bad=plan; bad.backing_pages--; tampered(&bad);
    bad=plan; bad.mappings--; tampered(&bad);
#endif

}

#ifndef CIXVPU_FW_PLAN_FRAME_ADDRESS
struct cixvpu_fw_slot_request {
    uint32_t width, height, stride_y, stride_uv, bitstream_bytes;
};
static int
build_slots(const void *image, size_t size, unsigned int cores,
    const struct cixvpu_fw_slot_request *request, struct cixvpu_fw_plan *out)
{
    (void)image; (void)size; (void)cores; (void)request; (void)out;
    return ENOTSUP;
}
#else
#define build_slots cixvpu_fw_plan_build_frame_slots
#endif

static void
slot_tests(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE];
    struct cixvpu_fw_slot_request request = { 2, 4, 4097, 2051, 4097 };
    struct cixvpu_fw_plan plan;

    fixture(image);
    put32(image + 96, 420736);
    put32(image + 100, 0x70000);
    put32(image + 104, 15);
    put32(image + 108, 0x7fff);
    put32(image + 172, 0x7f000);
    put32(image + 176, 0);
    /* Real builder must replace the absent-service runtime RED. */
    CHECK(build_slots(image, 420736, 1, &request, &plan) == 0);
#ifdef CIXVPU_FW_PLAN_FRAME_ADDRESS
    struct cixvpu_fw_plan base, bad, canary;
    struct cixvpu_fw_slot_span span, previous;
    struct cixvpu_fw_plan_mapping map, oldmap;
    struct cixvpu_fw_plan_page page, oldpage;
    struct cixvpu_fw_slot_request invalid;
    static const uint32_t addresses[] = { 0x70000000, 0x70005000, 0x24400000 };
    static const uint32_t bytes[] = { 16388, 4102, 4097 };
    static const uint32_t pages[] = { 5, 2, 2 };
    static const uint32_t owners[] = { 385, 390, 392 };
    static const enum cixvpu_fw_plan_role roles[] = {
        CIXVPU_FW_PLAN_FRAME_Y, CIXVPU_FW_PLAN_FRAME_UV,
        CIXVPU_FW_PLAN_BITSTREAM
    };
    CHECK(build_boot_rpc(image, 420736, 1, &base) == 0);
    CHECK(base.slots_enabled == 0 && base.slots.width == 0 &&
        base.slots.height == 0 && base.slots.stride_y == 0 &&
        base.slots.stride_uv == 0 && base.slots.bitstream_bytes == 0);
    CHECK(plan.boot_rpc == 1 && plan.slots_enabled == 1 &&
        plan.backing_pages == 409 && plan.mappings == 402);
    for (unsigned int i = 0; i < 385; i++) {
        CHECK(cixvpu_fw_plan_page(&base, i, &oldpage) == 0);
        CHECK(cixvpu_fw_plan_page(&plan, i, &page) == 0);
        CHECK(memcmp(&page, &oldpage, sizeof(page)) == 0);
        CHECK(cixvpu_fw_plan_mapping(&base, i, &oldmap) == 0);
        CHECK(cixvpu_fw_plan_mapping(&plan, i, &map) == 0);
        CHECK(map.address == oldmap.address && map.backing_index == oldmap.backing_index &&
            map.leaf_backing_index == oldmap.leaf_backing_index + 17 &&
            map.role == oldmap.role && map.attribute == oldmap.attribute &&
            map.permission == oldmap.permission);
    }
    for (unsigned int slot = 0; slot < 3; slot++) {
        CHECK(cixvpu_fw_plan_slot(&plan, slot, &span) == 0);
        CHECK(span.address == addresses[slot] && span.bytes == bytes[slot] &&
            span.rounded_bytes == pages[slot] * 4096 &&
            span.first_backing == owners[slot] && span.pages == pages[slot]);
        for (unsigned int j = 0; j < pages[slot]; j++) {
            CHECK(cixvpu_fw_plan_page(&plan, owners[slot] + j, &page) == 0);
            CHECK(page.role == roles[slot] && page.ordinal == j &&
                page.core == UINT32_MAX && page.image_bytes == 0 &&
                page.image_offset == 0 && page.attribute == CIXVPU_MMU_SHARED_RW &&
                page.permission == CIXVPU_MMU_WRITE);
            CHECK(cixvpu_fw_plan_mapping(&plan, owners[slot] + j, &map) == 0);
            CHECK(map.address == addresses[slot] + j * 4096 &&
                map.backing_index == owners[slot] + j && map.role == roles[slot] &&
                map.leaf_backing_index == (slot == 2 ? 408U : 407U));
            /* Full RPC logical reserve, not merely mapped128-page prefix. */
            CHECK(map.address >= 0x24004000);
        }
    }
    /* Five live PTEs share the second bootstrap leaf, beyond its four pages. */
    for (unsigned int j = 0; j < 5; j++) {
        CHECK(cixvpu_fw_plan_mapping(&plan, 394 + j, &map) == 0);
        CHECK(map.address == 0x24004000 + j * 4096 &&
            map.backing_index == 394 + j && map.leaf_backing_index == 406 &&
            map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA &&
            map.attribute == CIXVPU_MMU_SHARED_RW && map.permission == CIXVPU_MMU_WRITE);
    }
    CHECK(cixvpu_fw_plan_mapping(&plan, 399, &map) == 0 &&
        map.address == 0x241ac000 && map.backing_index == 399 &&
        map.leaf_backing_index == 406 && map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA);
    CHECK(cixvpu_fw_plan_mapping(&plan, 400, &map) == 0 &&
        map.address == 0x241bc000 && map.backing_index == 400 &&
        map.leaf_backing_index == 406 && map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA);
    CHECK(cixvpu_fw_plan_mapping(&plan, 401, &map) == 0 &&
        map.address == 0x241c2000 && map.backing_index == 401 &&
        map.leaf_backing_index == 406 && map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA);
    CHECK(cixvpu_fw_plan_page(&plan, 402, &page) == 0 && page.role == CIXVPU_FW_PLAN_ROOT);
    CHECK(cixvpu_fw_plan_page(&plan, 407, &page) == 0 && page.leaf_address == 0x70000000);
    CHECK(cixvpu_fw_plan_page(&plan, 408, &page) == 0 && page.leaf_address == 0x24400000);
    compose(&plan);
    /* Literal composed table words with discontiguous bus pages. */
    uint8_t root[4096] = {0}, input[4096] = {0}, output[4096] = {0};
    uint32_t word;
    CHECK(cixvpu_mmu_link(root, 4096, 0x70000000, UINT64_C(0x103000000)) == 0);
    CHECK(cixvpu_mmu_link(root, 4096, 0x24400000, UINT64_C(0x205000000)) == 0);
    for (unsigned int i = 385; i < 394; i++) {
        CHECK(cixvpu_fw_plan_mapping(&plan, i, &map) == 0);
        CHECK(cixvpu_mmu_map(i < 392 ? input : output, 4096, map.address,
            UINT64_C(0x400000000) + (uint64_t)(i - 385) * 0x3000,
            map.attribute, map.permission) == 0);
    }
    for (unsigned int i = 0; i < 1024; i++) {
        CHECK(cixvpu_mmu_lookup(root, 4096, i, &word) == 0);
        CHECK(word == (i == 448 ? UINT32_C(0x0040c001) :
            i == 145 ? UINT32_C(0x00814001) : 0));
        CHECK(cixvpu_mmu_lookup(input, 4096, i, &word) == 0);
        CHECK(word == (i < 7 ? UINT32_C(0xc1000003) + i * 12 : 0));
        CHECK(cixvpu_mmu_lookup(output, 4096, i, &word) == 0);
        CHECK(word == (i < 2 ? UINT32_C(0xc1000057) + i * 12 : 0));
    }
    memset(&span, 0xa5, sizeof(span)); previous = span;
    CHECK(cixvpu_fw_plan_slot(&base, 0, &span) == ENOTSUP);
    CHECK(memcmp(&span, &previous, sizeof(span)) == 0);
    CHECK(cixvpu_fw_plan_slot(&plan, 3, &span) == ERANGE);
    CHECK(cixvpu_fw_plan_slot(&plan, UINT32_MAX, &span) == ERANGE);
    CHECK(memcmp(&span, &previous, sizeof(span)) == 0);
    CHECK(cixvpu_fw_plan_slot(NULL, 0, &span) == EINVAL);
    CHECK(cixvpu_fw_plan_slot(&plan, 0, NULL) == EINVAL);
    CHECK(cixvpu_fw_plan_slot(&plan, 0, (void *)&plan) == EINVAL);
    memset(&canary, 0xa5, sizeof(canary));
#define SLOT_BAD(field, value, error) do { \
    invalid = request; invalid.field = (value); bad = canary; \
    CHECK(build_slots(image, 420736, 1, &invalid, &bad) == (error)); \
    CHECK(memcmp(&bad, &canary, sizeof(bad)) == 0); \
} while (0)
    SLOT_BAD(width, 0, EINVAL); SLOT_BAD(width, 3, EINVAL);
    SLOT_BAD(width, 65536, EINVAL); SLOT_BAD(height, 1, EINVAL);
    SLOT_BAD(height, 0, EINVAL); SLOT_BAD(height, 65536, EINVAL);
    SLOT_BAD(stride_y, 1, EINVAL); SLOT_BAD(stride_uv, 1, EINVAL);
    SLOT_BAD(stride_y, UINT32_MAX, EINVAL); SLOT_BAD(stride_uv, UINT32_MAX, EINVAL);
    SLOT_BAD(stride_y, 0x40000000, E2BIG); /* Product/rounding cannot wrap. */
    SLOT_BAD(stride_uv, 0x40000000, E2BIG);
    SLOT_BAD(bitstream_bytes, 0, EINVAL);
    SLOT_BAD(bitstream_bytes, UINT32_MAX, E2BIG);
    SLOT_BAD(bitstream_bytes, 0x400001, E2BIG);
#undef SLOT_BAD
    for (unsigned int i = 0; i < 4; i++) {
        const unsigned int cores[] = {0, 2, 4, UINT32_MAX};
        bad = canary; CHECK(build_slots(image, 420736, cores[i], &request, &bad) == EINVAL);
        CHECK(memcmp(&bad, &canary, sizeof(bad)) == 0);
    }
    bad = canary; image[4] = 6;
    CHECK(build_slots(image, 420736, 1, &request, &bad) == EINVAL);
    CHECK(memcmp(&bad, &canary, sizeof(bad)) == 0); image[4] = 5;
    CHECK(build_slots(NULL, 420736, 1, &request, &bad) == EINVAL);
    CHECK(build_slots(image, 179, 1, &request, &bad) == EINVAL);
    CHECK(build_slots(image, 420736, 1, NULL, &bad) == EINVAL);
    CHECK(build_slots(image, 420736, 1, &request, NULL) == EINVAL);
    /* Reject publication into the immutable request or inspected image. */
    CHECK(build_slots(image, 420736, 1, &request, (void *)&request) == EINVAL);
    CHECK(build_slots(image, 420736, 1, &request, (void *)image) == EINVAL);
    invalid = (struct cixvpu_fw_slot_request){65536, 2, 65536, 65536, 1};
    CHECK(build_slots(image, 420736, 1, &invalid, &bad) == EINVAL);
    invalid.width = 65534;
    CHECK(build_slots(image, 420736, 1, &invalid, &bad) == 0);
    CHECK(cixvpu_fw_plan_slot(&bad, CIXVPU_FW_SLOT_Y, &span) == 0 &&
        span.bytes == 131072 && span.pages == 32);
    /* Exact aggregate2048 owners, then one additional output page fails. */

    request = (struct cixvpu_fw_slot_request){2, 4, 700000, 4096, 962 * 4096};
    CHECK(build_slots(image, 420736, 1, &request, &bad) == 0);
    CHECK(bad.backing_pages == 2048 && bad.mappings == 2041);
    request.bitstream_bytes += 1;
    CHECK(build_slots(image, 420736, 1, &request, &plan) == E2BIG);
    /* General quota derives from the image, not the selected390-owner fixture. */
    uint8_t small[CIXVPU_FW_HEADER_SIZE];
    fixture(small);
    request = (struct cixvpu_fw_slot_request){2, 4, 700000, 4096, 1014 * 4096};
    CHECK(build_slots(small, 8192, 1, &request, &plan) == 0);
    CHECK(plan.backing_pages == 1989 && plan.mappings == 1982);
    /* Exact one-leaf input; one row-stride byte needs a second FRAME leaf. */

    request = (struct cixvpu_fw_slot_request){2, 2, 1048576, 2097152, 1};
    CHECK(build_slots(image, 420736, 1, &request, &plan) == 0);
    request.stride_y++;
    CHECK(build_slots(image, 420736, 1, &request, &bad) == 0 &&
        bad.backing_pages == 1427 && bad.mappings == 1419);
    request = (struct cixvpu_fw_slot_request){2, 4, 4097, 2051, 0x400000};
    CHECK(build_slots(image, 420736, 1, &request, &plan) == 0);
    CHECK(cixvpu_fw_plan_slot(&plan, CIXVPU_FW_SLOT_BITSTREAM, &span) == 0 &&
        span.pages == 1024 && span.rounded_bytes == 0x400000);
    request = (struct cixvpu_fw_slot_request){2, 4, 4097, 2051, 4097};
    CHECK(build_slots(image, 420736, 1, &request, &plan) == 0);

#define SLOT_TAMPER(field, value) do { \
    bad = plan; bad.field = (value); tampered(&bad); \
    span = previous; CHECK(cixvpu_fw_plan_slot(&bad, 0, &span) != 0); \
    CHECK(memcmp(&span, &previous, sizeof(span)) == 0); \
} while (0)
    SLOT_TAMPER(slots_enabled, 0); SLOT_TAMPER(slots_enabled, 2);
    SLOT_TAMPER(slots_enabled, UINT32_MAX); SLOT_TAMPER(slots.width, 0);
    SLOT_TAMPER(slots.height, UINT32_MAX); SLOT_TAMPER(slots.stride_y, 0);
    SLOT_TAMPER(slots.stride_uv, UINT32_MAX); SLOT_TAMPER(slots.bitstream_bytes, 0);
    SLOT_TAMPER(backing_pages, plan.backing_pages - 1);
    SLOT_TAMPER(mappings, plan.mappings - 1);
    SLOT_TAMPER(boot_rpc, 0); SLOT_TAMPER(boot_rpc, 2);
    bad = base; bad.slots.width = 2; tampered(&bad);
#undef SLOT_TAMPER
#endif
}

/* Breaks caught: one-leaf-only input, UV indexed within its plane instead of
 * the FRAME VA, omitted second table/quota owner, and PTE1023 -> PTE0 alias. */
static void
team_frame_tests(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE], root[4096] = {0};
    uint8_t leaves[2][4096] = {{0}};
    struct cixvpu_fw_slot_request request = {2048, 1500, 2048, 2048, 65536};
    struct cixvpu_fw_plan plan, bad, before;
    struct cixvpu_fw_slot_span span;
    struct cixvpu_fw_plan_page page;
    struct cixvpu_fw_plan_mapping map;
    uint32_t value;
    static const uint32_t leaf_vas[] = {
        0, 0x10000000, 0x20000000, 0x24000000, 0x70000000, 0x70400000, 0x24400000
    };

    fixture(image);
    put32(image + 96, 420736); put32(image + 100, 0x70000);
    put32(image + 104, 15); put32(image + 108, 0x7fff);
    put32(image + 172, 0x7f000); put32(image + 176, 0);
    CHECK(build_slots(image, 420736, 1, &request, &plan) == 0);
    CHECK(plan.backing_pages == 1542 && plan.mappings == 1534);
    CHECK(cixvpu_fw_plan_slot(&plan, CIXVPU_FW_SLOT_Y, &span) == 0 &&
        span.address == 0x70000000 && span.bytes == 3072000 &&
        span.rounded_bytes == 3072000 && span.pages == 750 && span.first_backing == 385);
    CHECK(cixvpu_fw_plan_slot(&plan, CIXVPU_FW_SLOT_UV, &span) == 0 &&
        span.address == 0x702ee000 && span.bytes == 1536000 &&
        span.rounded_bytes == 1536000 && span.pages == 375 && span.first_backing == 1135);
    CHECK(cixvpu_fw_plan_slot(&plan, CIXVPU_FW_SLOT_BITSTREAM, &span) == 0 &&
        span.address == 0x24400000 && span.pages == 16 && span.first_backing == 1510);
    CHECK(cixvpu_fw_plan_page(&plan, 1534, &page) == 0 && page.role == CIXVPU_FW_PLAN_ROOT);
    for (unsigned int i = 0; i < 7; i++) {
        CHECK(cixvpu_fw_plan_page(&plan, 1535 + i, &page) == 0 &&
            page.role == CIXVPU_FW_PLAN_LEAF && page.leaf_address == leaf_vas[i]);
        CHECK(cixvpu_mmu_link(root, sizeof(root), page.leaf_address, test_bus(1535 + i)) == 0);
    }
    for (unsigned int i = 0; i < 1125; i++) {
        unsigned int leaf = i < 1024 ? 0 : 1;
        CHECK(cixvpu_fw_plan_mapping(&plan, 385 + i, &map) == 0 &&
            map.address == 0x70000000 + i * 4096 && map.backing_index == 385 + i &&
            map.leaf_backing_index == 1539 + leaf &&
            map.role == (i < 750 ? CIXVPU_FW_PLAN_FRAME_Y : CIXVPU_FW_PLAN_FRAME_UV));
        CHECK(cixvpu_mmu_map(leaves[leaf], 4096, map.address, test_bus(map.backing_index),
            map.attribute, map.permission) == 0);
    }
    CHECK(cixvpu_mmu_lookup(root, 4096, 448, &value) == 0 &&
        value == ((uint32_t)(test_bus(1539) >> 12) << 2 | 1));
    CHECK(cixvpu_mmu_lookup(root, 4096, 449, &value) == 0 &&
        value == ((uint32_t)(test_bus(1540) >> 12) << 2 | 1));
    CHECK(cixvpu_mmu_lookup(leaves[0], 4096, 1023, &value) == 0 &&
        value == ((uint32_t)(test_bus(1408) >> 12) << 2 | 0xc0000003));
    CHECK(cixvpu_mmu_lookup(leaves[1], 4096, 0, &value) == 0 &&
        value == ((uint32_t)(test_bus(1409) >> 12) << 2 | 0xc0000003));
    CHECK(cixvpu_mmu_lookup(leaves[1], 4096, 100, &value) == 0 &&
        value == ((uint32_t)(test_bus(1509) >> 12) << 2 | 0xc0000003));
    for (unsigned int i = 101; i < 1024; i++)
        CHECK(cixvpu_mmu_lookup(leaves[1], 4096, i, &value) == 0 && value == 0);
    for (unsigned int i = 1510; i < 1526; i++)
        CHECK(cixvpu_fw_plan_mapping(&plan, i, &map) == 0 &&
            map.leaf_backing_index == 1541 && map.address == 0x24400000 + (i-1510)*4096);
    /* The new leaf consumes quota too: exactly2048 owners, then one byte fails. */
    request.bitstream_bytes = 522 * 4096;
    CHECK(build_slots(image, 420736, 1, &request, &bad) == 0 &&
        bad.backing_pages == 2048 && bad.mappings == 2040);
    memset(&bad, 0xa5, sizeof(bad)); memcpy(&before, &bad, sizeof(before));
    request.bitstream_bytes++;
    CHECK(build_slots(image, 420736, 1, &request, &bad) == E2BIG &&
        memcmp(&bad, &before, sizeof(bad)) == 0);
    request = (struct cixvpu_fw_slot_request){2, 2, 2097153, 2, 1};
    CHECK(build_slots(image, 420736, 1, &request, &bad) == E2BIG); /* Y >4MiB. */
    request = (struct cixvpu_fw_slot_request){2, 2, 2, 4194305, 1};
    CHECK(build_slots(image, 420736, 1, &request, &bad) == E2BIG); /* UV >4MiB. */
    request = (struct cixvpu_fw_slot_request){2048, 1500, INT32_MAX, INT32_MAX, 1};
    CHECK(build_slots(image, 420736, 1, &request, &bad) == E2BIG);
}

static void session_work_layout_tests(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE];
    const struct cixvpu_fw_slot_request slots = {2048, 1500, 2048, 2048, 65536};
    struct cixvpu_fw_plan plan, original;
    struct cixvpu_fw_plan_mapping map;
    struct cixvpu_fw_plan_page page;
    fixture(image);
    put32(image + 96, 420736);
    put32(image + 100, 0x70000);
    put32(image + 104, 15);
    put32(image + 108, 0x7fff);
    put32(image + 172, 0x7f000);
    put32(image + 176, 0);
    /* LSID1 can execute on physical core 1. Its firmware also reads the
     * header at virtual address zero, so both firmware instances are mapped. */
    CHECK(cixvpu_fw_plan_build_frame_session(image, 420736, 2, &slots, 1025, 2050, &plan) == 0);
    CHECK(plan.cores == 2);
    CHECK(
        cixvpu_fw_plan_build_frame_session(image, 420736, 1, &slots, 1025, 2050, &plan) == 0);
    CHECK(plan.protected_pages == 1025 && plan.outbuf_pages == 2050);
    unsigned int boot_pages = 0;
    for (unsigned int i = 0; i < plan.mappings; i++) {
        CHECK(cixvpu_fw_plan_mapping(&plan, i, &map) == 0);
        CHECK(cixvpu_fw_plan_page(&plan, map.leaf_backing_index, &page) == 0);
        CHECK(page.leaf_address == (map.address & ~0x3fffffU));
        if (map.address < 0x20000000U || map.address >= 0x24000000U)
            continue;
        CHECK(map.address == 0x20000000U + boot_pages * 4096);
        CHECK(map.role == CIXVPU_FW_PLAN_RPC_DATA);
        CHECK(cixvpu_fw_plan_page(&plan, map.backing_index, &page) == 0);
        CHECK(page.role == map.role && page.ordinal == boot_pages);
        boot_pages++;
    }
    CHECK(boot_pages == 2048);
    const unsigned int start = plan.mappings - 3075;
    for (unsigned int i = 0; i < 3075; i++) {
        const unsigned int offset = i < 1025 ? i : i - 1025;
        const uint32_t base = i < 1025 ? 0x24800000U : 0x70800000U;
        CHECK(cixvpu_fw_plan_mapping(&plan, start + i, &map) == 0);
        CHECK(
            map.address == base + offset * 4096 && map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA);
        CHECK(cixvpu_fw_plan_page(&plan, map.leaf_backing_index, &page) == 0);
        CHECK(page.role == CIXVPU_FW_PLAN_LEAF &&
              page.leaf_address == (map.address & ~0x3fffffU));
        CHECK(cixvpu_fw_plan_page(&plan, map.backing_index, &page) == 0);
        CHECK(page.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA && page.ordinal == i);
    }
    original = plan;
    CHECK(cixvpu_fw_plan_build_frame_session(image, 420736, 1, &slots, 0, 2, &plan) == EINVAL);
    CHECK(cixvpu_fw_plan_build_frame_session(image, 420736, 1, &slots, 1, 0, &plan) == EINVAL);
    CHECK(cixvpu_fw_plan_build_frame_session(image, 420736, 1, &slots, UINT32_MAX, 2, &plan) ==
          E2BIG);
    CHECK(memcmp(&original, &plan, sizeof(plan)) == 0);
    /* Each reservation fits alone, yet their combined backing exceeds quota. */
    CHECK(cixvpu_fw_plan_build_frame_session(image, 420736, 1, &slots, CIXVPU_FW_SESSION_MAX_PAGES / 2,
            CIXVPU_FW_SESSION_MAX_PAGES / 2, &plan) ==
          E2BIG);
    CHECK(memcmp(&original, &plan, sizeof(plan)) == 0);
    plan.tables--;
    CHECK(cixvpu_fw_plan_mapping(&plan, start, &map) == EINVAL);
}

static void
frame_probe_tests(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE];
    struct cixvpu_fw_slot_request request = {2048, 1500, 2048, 2048, 65536};
    struct cixvpu_fw_plan plan, old, before;
    struct cixvpu_fw_plan_page page;
    struct cixvpu_fw_plan_mapping map;
    struct cixvpu_fw_slot_span old_span, new_span;

    fixture(image);
    put32(image + 96, 420736); put32(image + 100, 0x70000);
    put32(image + 104, 15); put32(image + 108, 0x7fff);
    put32(image + 172, 0x7f000); put32(image + 176, 0);
    CHECK(cixvpu_fw_plan_build_frame_probe(image, 420736, 1, &request, &plan) == 0);
    CHECK(plan.outbuf_pages == 256 && plan.mappings == 1790 && plan.backing_pages == 1799);
    CHECK(build_slots(image, 420736, 1, &request, &old) == 0 && old.outbuf_pages == 0);
    for (unsigned int slot = 0; slot < 3; slot++) {
        CHECK(cixvpu_fw_plan_slot(&old, slot, &old_span) == 0);
        CHECK(cixvpu_fw_plan_slot(&plan, slot, &new_span) == 0);
        CHECK(old_span.address == new_span.address &&
            old_span.rounded_bytes == new_span.rounded_bytes &&
            old_span.first_backing == new_span.first_backing);
        CHECK(new_span.address + new_span.rounded_bytes <= 0x70800000U);
    }
    CHECK(cixvpu_fw_plan_page(&plan, 1798, &page) == 0 &&
        page.role == CIXVPU_FW_PLAN_LEAF && page.leaf_address == 0x70800000U);
    for (unsigned int i = 0; i < 256; i++) {
        CHECK(cixvpu_fw_plan_page(&plan, 1534 + i, &page) == 0 &&
            page.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA && page.image_bytes == 0);
        CHECK(cixvpu_fw_plan_mapping(&plan, 1534 + i, &map) == 0 &&
            map.address == 0x70800000U + i * 4096 && map.backing_index == 1534 + i &&
            map.leaf_backing_index == 1798 && map.role == CIXVPU_FW_PLAN_FRAME_RPC_DATA &&
            map.attribute == CIXVPU_MMU_SHARED_RW && map.permission == CIXVPU_MMU_WRITE);
    }
    before = plan;
    before.outbuf_pages = 255;
    tampered(&before);
    before = plan;
    before.outbuf_pages = 0;
    tampered(&before);
    request.bitstream_bytes = 265 * 4096;
    CHECK(cixvpu_fw_plan_build_frame_probe(image, 420736, 1, &request, &plan) == 0 &&
        plan.backing_pages == 2048);
    memset(&plan, 0xa5, sizeof(plan));
    memcpy(&before, &plan, sizeof(before));
    request.bitstream_bytes++;
    CHECK(cixvpu_fw_plan_build_frame_probe(image, 420736, 1, &request, &plan) == E2BIG &&
        memcmp(&plan, &before, sizeof(plan)) == 0);
}


static void
rpc_memory(void)
{
	uint8_t wire[12] = {0};
	struct cixvpu_rpc_request r = {0};
	const struct cixvpu_rpc_reservation region = { 0x30000000, 0x10000000 };
	struct cixvpu_rpc_extent extent = {0};
	put32(wire, 19176); put32(wire + 4, 1733208);
	wire[8] = 0; wire[9] = 12;
	CHECK(cixvpu_rpc_decode_memory(2, wire, sizeof(wire), &r) == 0);
	CHECK(r.bytes == 19176 && r.capacity == 1733208 && r.alignment == 4096 && r.region == 0);
	CHECK(cixvpu_rpc_fit(&region, &r, 0x30000100, &extent) == 0);
	CHECK(extent.address == 0x30001000 && extent.committed == 20480 && extent.reserved == 1736704);
	wire[9] = 22;
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == 0);
	CHECK(cixvpu_rpc_fit(&region, &r, 0x30000001, &extent) == 0 && extent.address == 0x30400000);
	/* Reusing any output on rejection must preserve the valid allocation. */
	struct cixvpu_rpc_extent saved = extent;
	CHECK(cixvpu_rpc_fit(&region, &r, 0x3ff00000, &extent) == ENOSPC);
	CHECK(memcmp(&saved, &extent, sizeof(extent)) == 0);
	wire[8] = 2;
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == EPROTO);
	wire[8] = 1; wire[9] = 32;
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == EPROTO);
	wire[9] = 8;
	CHECK(cixvpu_rpc_decode_memory(2, wire, 11, &r) == EPROTO);
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == 0 && r.alignment == 4096);
	put32(wire, 42); put32(wire+4, 41);
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == EPROTO);
	put32(wire, extent.address); put32(wire+4, 30001);
	CHECK(cixvpu_rpc_decode_memory(3, wire, 8, &r) == 0);
	uint32_t committed = 0;
	CHECK(cixvpu_rpc_resize_extent(&extent, &r, &committed) == 0 && committed == 32768);
	put32(wire+4, extent.reserved+1);
	CHECK(cixvpu_rpc_decode_memory(3, wire, 8, &r) == 0);
	CHECK(cixvpu_rpc_resize_extent(&extent, &r, &committed) == ENOSPC && committed == 32768);
	put32(wire, extent.address+4096);
	CHECK(cixvpu_rpc_decode_memory(3, wire, 8, &r) == 0);
	CHECK(cixvpu_rpc_resize_extent(&extent, &r, &committed) == EINVAL);
	put32(wire, extent.address);
	CHECK(cixvpu_rpc_decode_memory(4, wire, 4, &r) == 0 && r.address == extent.address);
	CHECK(cixvpu_rpc_decode_memory(4, wire, 8, &r) == EPROTO);
	put32(wire, extent.address+1);
	CHECK(cixvpu_rpc_decode_memory(4, wire, 4, &r) == EPROTO);
	CHECK(cixvpu_rpc_decode_memory(5, wire, 4, &r) == ENOTSUP);
	/* Exact end, one additional page and overflow in the frame aperture. */
	const struct cixvpu_rpc_reservation end = { 0xefffe000, 8192 };
	wire[8] = 1; wire[9] = 12;
	put32(wire, 0); put32(wire+4, 8192);
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == 0);
	CHECK(cixvpu_rpc_fit(&end, &r, end.base, &extent) == 0);
	CHECK(extent.committed == 0 && extent.reserved == 8192);
	CHECK(cixvpu_rpc_fit(&end, &r, end.base + 1, &extent) == ENOSPC);
	CHECK(cixvpu_rpc_fit(&region, &r, region.base, &extent) == EINVAL);
	put32(wire, UINT32_MAX); put32(wire+4, UINT32_MAX);
	CHECK(cixvpu_rpc_decode_memory(2, wire, 12, &r) == 0);
	CHECK(cixvpu_rpc_fit(&end, &r, end.base, &extent) == ENOSPC);
}

int
main(void)
{
    uint8_t image[CIXVPU_FW_HEADER_SIZE];
    struct cixvpu_fw_info parsed;
    struct cixvpu_fw_plan plan, bad;
    struct cixvpu_fw_plan_page page, old_page;
    struct cixvpu_fw_plan_mapping map, old_map;
    unsigned int n, i;
    static const enum cixvpu_fw_plan_role common_roles[] = {
        CIXVPU_FW_PLAN_MSG_HOST, CIXVPU_FW_PLAN_MSG_MVE,
        CIXVPU_FW_PLAN_BUF_IN_HOST, CIXVPU_FW_PLAN_BUF_IN_MVE,
        CIXVPU_FW_PLAN_BUF_OUT_HOST, CIXVPU_FW_PLAN_BUF_OUT_MVE,
        CIXVPU_FW_PLAN_RPC
    };

    rpc_memory();
    fixture(image);
    CHECK(cixvpu_fw_plan_build(image, 8192, 2, &plan) == 0);
    CHECK(plan.backing_pages == 149); /* 2+2*3+2+7+128+1+3. */
    CHECK(plan.mappings == 149);     /* 2*(2+3+2)+7+128. */
    for (i = 0; i < 7; i++) {
        CHECK(cixvpu_fw_plan_mapping(&plan, 14 + i, &map) == 0);
        CHECK(map.address == 0x10079000 + i * 4096 &&
            map.role == common_roles[i]);
        CHECK(cixvpu_fw_plan_page(&plan, map.backing_index, &page) == 0);
        CHECK(page.ordinal == 0 && page.core == CIXVPU_FW_PLAN_NO_CORE);
    }
    CHECK(cixvpu_fw_plan_page(&plan, 0, &page) == 0);
    CHECK(page.image_offset == 0 && page.image_bytes == 4096);
    CHECK(cixvpu_fw_plan_page(&plan, 1, &page) == 0);
    CHECK(page.role == CIXVPU_FW_PLAN_TEXT && page.image_offset == 4096 &&
        page.image_bytes == 1 && page.attribute == CIXVPU_MMU_PRIVATE &&
        page.permission == CIXVPU_MMU_EXECUTE);
    CHECK(cixvpu_fw_plan_mapping(&plan, 0, &map) == 0);
    CHECK(map.address == 0x1000 && map.backing_index == 0);
    CHECK(cixvpu_fw_plan_mapping(&plan, 7, &map) == 0);
    CHECK(map.address == 0x01001000 && map.backing_index == 0);
    CHECK(cixvpu_fw_plan_mapping(&plan, 4, &map) == 0);
    CHECK(map.address == 0xa000 && map.backing_index == 8 &&
        map.role == CIXVPU_FW_PLAN_SHARED &&
        map.attribute == CIXVPU_MMU_PRIVATE &&
        map.permission == CIXVPU_MMU_WRITE);
    CHECK(cixvpu_fw_plan_mapping(&plan, 11, &map) == 0);
    CHECK(map.address == 0x0100a000 && map.backing_index == 8);
    CHECK(cixvpu_fw_plan_mapping(&plan, 6, &map) == 0);
    CHECK(map.address == 0xd000 && map.backing_index == 4);
    CHECK(cixvpu_fw_plan_mapping(&plan, 14, &map) == 0);
    CHECK(map.address == 0x10079000 &&
        map.role == CIXVPU_FW_PLAN_MSG_HOST &&
        map.attribute == CIXVPU_MMU_COHERENT &&
        map.permission == CIXVPU_MMU_WRITE);
    CHECK(cixvpu_fw_plan_mapping(&plan, 20, &map) == 0);
    CHECK(map.address == 0x1007f000 && map.role == CIXVPU_FW_PLAN_RPC);
    CHECK(cixvpu_fw_plan_mapping(&plan, 21, &map) == 0);
    CHECK(map.address == 0x10100000 && map.role == CIXVPU_FW_PLAN_PRINT &&
        map.attribute == CIXVPU_MMU_SHARED_RW &&
        map.permission == CIXVPU_MMU_WRITE);
    CHECK(cixvpu_fw_plan_mapping(&plan, 148, &map) == 0);
    CHECK(map.address == 0x1017f000);
    for (n = 1; n <= 4; n++) {
        CHECK(cixvpu_fw_plan_build(image, 8192, n, &plan) == 0);
        compose(&plan);
    }
    /* Exhaustive six-bit BSS patterns exercise shared override and holes. */
    for (i = 0; i < 64; i++) {
        put32(image + 108, i);
        for (n = 1; n <= 4; n++) {
            CHECK(cixvpu_fw_plan_build(image, 8192, n, &plan) == 0);
            compose(&plan);
        }
    }
    fixture(image);
    put32(image + 100, 8192);
    put32(image + 172, 16384);
    CHECK(cixvpu_fw_parse(image, 8192, &parsed) == CIXVPU_FW_OK);
    build_error(image, 8192, 1); /* Parser accepts; +0x1000 overlaps BSS. */
    fixture(image);
    put32(image + 96, 1048576);
    put32(image + 100, 1048576);
    put32(image + 104, 0);
    put32(image + 172, 1048576);
    put32(image + 176, 0);
    CHECK(cixvpu_fw_parse(image, 1048576, &parsed) == CIXVPU_FW_OK);
    build_error(image, 1048576, 1); /* Text starts after the region's first page. */
    fixture(image);
    build_error(image, 8192, 0);
    build_error(image, 8192, 5);
    build_error(image, 8192, UINT32_MAX);
    build_error(image, 179, 1);
    build_error(NULL, 8192, 1);
    CHECK(cixvpu_fw_plan_build(image, 8192, 1, NULL) != 0);
    CHECK(cixvpu_fw_plan_build(image, SIZE_MAX, 1, &plan) == 0);
    CHECK(cixvpu_fw_plan_build(image, 8192, 1, &plan) == 0);
    memset(&page, 0x5a, sizeof(page));
    old_page = page;
    memset(&map, 0xa5, sizeof(map));
    old_map = map;
    CHECK(cixvpu_fw_plan_page(&plan, plan.backing_pages, &page) != 0);
    CHECK(memcmp(&page, &old_page, sizeof(page)) == 0);
    CHECK(cixvpu_fw_plan_mapping(&plan, plan.mappings, &map) != 0);
    CHECK(memcmp(&map, &old_map, sizeof(map)) == 0);
    CHECK(cixvpu_fw_plan_page(&plan, UINT32_MAX, &page) != 0);
    CHECK(cixvpu_fw_plan_mapping(&plan, UINT32_MAX, &map) != 0);
    CHECK(cixvpu_fw_plan_page(&plan, 0, NULL) != 0);
    CHECK(cixvpu_fw_plan_mapping(&plan, 0, NULL) != 0);
    tampered(NULL);
#define BAD(field, value) do { bad = plan; bad.field = (value); tampered(&bad); } while (0)
    BAD(cores, UINT32_MAX);
    BAD(cores, 0);
    BAD(backing_pages, UINT32_MAX);
    BAD(mappings, UINT32_MAX);
    BAD(info.major, 2);
    BAD(info.text_size, UINT32_MAX);
    BAD(info.text_size, 0);
    BAD(info.text_pages, UINT32_MAX);
    BAD(info.bss_pages, UINT32_MAX);
    BAD(info.bss_address, UINT32_MAX);
    BAD(info.bss_address, 0);
    BAD(info.shared_address, UINT32_MAX);
    BAD(info.shared_size, UINT32_MAX);
    BAD(info.shared_pages, UINT32_MAX);
    BAD(info.private_pages, UINT32_MAX);
    bad = plan;
    bad.info.bitmap[0] ^= 1;
    tampered(&bad);
    memset(&bad, 0xff, sizeof(bad));
    tampered(&bad);
    memset(&bad, 0, sizeof(bad));
    tampered(&bad);
    /* Word boundary: private bits31/33, shared bit32, even when set. */
    fixture(image);
    put32(image + 96, 180);
    put32(image + 100, 0x2000);
    put32(image + 104, 64);
    put32(image + 108, UINT32_C(1) << 31);
    put32(image + 112, 3);
    put32(image + 172, 0x22000);
    put32(image + 176, 1);
    CHECK(cixvpu_fw_plan_build(image, 180, 2, &plan) == 0);
    CHECK(plan.backing_pages == 145 && plan.mappings == 143);
    CHECK(cixvpu_fw_plan_mapping(&plan, 1, &map) == 0);
    CHECK(map.address == 0x21000 && map.backing_index == 1);
    CHECK(cixvpu_fw_plan_mapping(&plan, 2, &map) == 0);
    CHECK(map.address == 0x22000 && map.backing_index == 5);
    CHECK(cixvpu_fw_plan_mapping(&plan, 3, &map) == 0);
    CHECK(map.address == 0x23000 && map.backing_index == 2);
    compose(&plan);
    /* Maximal private BSS, no shared pages, and ignored bitmap tail bits. */
    fixture(image);
    put32(image + 96, 180);
    put32(image + 100, 0x2000);
    put32(image + 104, 254);
    for (i = 0; i < 16; i++)
        put32(image + 108 + i * 4, UINT32_MAX);
    put32(image + 172, 0x100000);
    put32(image + 176, 0);
    CHECK(cixvpu_fw_plan_build(image, 180, 4, &plan) == 0);
    CHECK(plan.backing_pages == 1158 && plan.mappings == 1155);
    compose(&plan);
    /* Empty BSS is valid; maximal text still leaves the required first page. */
    fixture(image);
    put32(image + 96, 1044480);
    put32(image + 100, 1048576);
    put32(image + 104, 0);
    put32(image + 172, 1048576);
    put32(image + 176, 0);
    CHECK(cixvpu_fw_plan_build(image, 1044480, 4, &plan) == 0);
    CHECK(plan.backing_pages == 396); /* 255+135+1+5. */
    CHECK(plan.mappings == 1155);    /* 4*255+135. */
    compose(&plan);
    boot_rpc_tests();
    team_frame_tests();
    slot_tests();
    frame_probe_tests();
    session_work_layout_tests();
    printf("CIX VPU firmware plan: %u checks, 0 failures\n", checks);
    return 0;
}
