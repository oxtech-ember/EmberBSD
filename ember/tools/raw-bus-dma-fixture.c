/* Origin: EmberBSD; execute extracted raw bus_dma production paths. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t bus_addr_t, bus_size_t, paddr_t;
typedef uintptr_t vaddr_t;
typedef unsigned int u_int;

#define _BUS_DMAMAP_COHERENT 0x1
#define _BUS_DMAMAP_IS_BOUNCING 0x2
#define _BUS_DMA_IS_BOUNCING 0x4
#define _BUS_DMA_BUFTYPE_RAW 2
#define _BUS_DMA_BUFTYPE_LINEAR 1
#define _ARM32_NEED_BUS_DMA_BOUNCE 1
#define _RISCV_NEED_BUS_DMA_BOUNCE 1
#define __HAVE_MM_MD_DIRECT_MAPPED_PHYS 1
#define __predict_false(x) (x)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define uimin(a, b) MIN(a, b)
#define STAT_INCR(name) ((void)0)
#define KASSERT(x) assert(x)
#define PRIxBUSADDR PRIx64
#define PRIxPADDR PRIx64

#ifdef TEST_ARM
struct arm32_dma_range {
	paddr_t dr_sysbase;
	bus_addr_t dr_busbase;
	bus_size_t dr_len;
	uint32_t dr_flags;
};
struct arm32_bus_dma_tag {
	struct arm32_dma_range *_ranges;
	u_int _nranges;
};
struct arm32_bus_dma_cookie {
	int id_flags;
	void *id_bouncebuf;
};
typedef struct arm32_dma_range test_range;
typedef struct arm32_bus_dma_tag test_tag;
typedef struct arm32_bus_dma_tag *bus_dma_tag_t;
typedef struct bus_dma_map *bus_dmamap_t;
typedef struct bus_dma_segment bus_dma_segment_t;
#define COOKIE struct arm32_bus_dma_cookie
#else
struct riscv_dma_range {
	paddr_t dr_sysbase;
	bus_addr_t dr_busbase;
	bus_size_t dr_len;
	uint32_t dr_flags;
};
struct riscv_bus_dma_tag {
	struct riscv_dma_range *_ranges;
	u_int _nranges;
};
struct riscv_bus_dma_cookie {
	int id_flags;
	void *id_bouncebuf;
};
typedef struct riscv_dma_range test_range;
typedef struct riscv_bus_dma_tag test_tag;
typedef struct riscv_bus_dma_tag *bus_dma_tag_t;
typedef struct bus_dma_map *bus_dmamap_t;
typedef struct bus_dma_segment bus_dma_segment_t;
#define COOKIE struct riscv_bus_dma_cookie
#endif

struct bus_dma_segment {
	bus_addr_t ds_addr;
	bus_size_t ds_len;
	uint32_t _ds_flags;
	bus_addr_t _ds_paddr;
};

struct bus_dma_map {
	bus_size_t dm_mapsize;
	int dm_nsegs;
	int _dm_segcnt;
	bus_size_t dm_maxsegsz;
	bus_size_t _dm_maxmaxsegsz;
	bus_size_t _dm_size;
	bus_size_t _dm_boundary;
	int _dm_flags;
	void *_dm_origbuf;
	int _dm_buftype;
	void *_dm_vmspace;
	void *_dm_cookie;
	bus_dma_segment_t *dm_segs;
};

static unsigned int sync_count;
static vaddr_t synced_va[8];
static paddr_t synced_pa[8];
static size_t synced_len[8];
static paddr_t direct_limit;

static bool
mm_md_direct_mapped_phys(paddr_t pa, vaddr_t *vap)
{
	if (pa > direct_limit)
		return false;
	*vap = (vaddr_t)(UINT64_C(0x10000000) + pa);
	return true;
}

static _Noreturn void
panic(const char *fmt, ...)
{
	(void)fmt;
	fputs("unexpected panic in extracted production path\n", stderr);
	abort();
}

static void
_bus_dmamap_sync_segment(vaddr_t va, paddr_t pa, size_t len, int ops
#ifdef TEST_ARM
	, bool coherent
#endif
	)
{
	(void)ops;
#ifdef TEST_ARM
	assert(!coherent);
#endif
	assert(sync_count < 8);
	synced_va[sync_count] = va;
	synced_pa[sync_count] = pa;
	synced_len[sync_count] = len;
	sync_count++;
}

#include "production.h"

static void
reset_map(struct bus_dma_map *map, bus_dma_segment_t *out,
    COOKIE *cookie)
{
	memset(map, 0, sizeof(*map));
	memset(out, 0, 8 * sizeof(*out));
	map->dm_segs = out;
	map->_dm_segcnt = 8;
	map->_dm_size = 4096;
	map->dm_maxsegsz = 4096;
	map->_dm_maxmaxsegsz = 4096;
	map->_dm_cookie = cookie;
	map->_dm_flags = _BUS_DMAMAP_IS_BOUNCING;
	if (cookie != NULL)
		cookie->id_flags = _BUS_DMA_IS_BOUNCING;
	sync_count = 0;
}

static void
range_init(test_range *r, paddr_t pa, bus_addr_t bus,
    bus_size_t len, uint32_t flags)
{
	r->dr_sysbase = pa;
	r->dr_busbase = bus;
	r->dr_len = len;
	r->dr_flags = flags;
}

static void
run_vectors(void)
{
	test_range ranges[2];
	test_tag tag = { ._ranges = ranges, ._nranges = 2 };
	struct bus_dma_map map;
	bus_dma_segment_t mapped[8], raw[2];
	COOKIE cookie;
	int error;

	range_init(&ranges[0], 0x1000, 0x9000, 0x100, 0);
	range_init(&ranges[1], 0x4000, 0x20000, 0x100,
	    _BUS_DMAMAP_COHERENT);
	direct_limit = 0x40ff;
	reset_map(&map, mapped, &cookie);
	raw[0] = (bus_dma_segment_t){ .ds_addr = 0x1004, .ds_len = 8 };
	raw[1] = (bus_dma_segment_t){ .ds_addr = 0x4008, .ds_len = 8 };
	error = _bus_dmamap_load_raw(&tag, &map, raw, 2, 16, 0);
	assert(error == 0 && map.dm_nsegs == 2 && map.dm_mapsize == 16);
	assert((map._dm_flags & _BUS_DMAMAP_IS_BOUNCING) == 0);
	assert((cookie.id_flags & _BUS_DMA_IS_BOUNCING) == 0);
	_bus_dmamap_sync_linear(&tag, &map, 6, 6, 0);
	assert(sync_count == 1);
	assert(synced_pa[0] == 0x100a && synced_va[0] == 0x1000100a &&
	    synced_len[0] == 2);

	/* Cross the raw segment boundary: bus offsets must resolve to physical. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[1], 0x4000, 0x20000, 0x100, 0);
	direct_limit = 0x40ff;
	error = _bus_dmamap_load_raw(&tag, &map, raw, 2, 16, 0);
	assert(error == 0);
	_bus_dmamap_sync_linear(&tag, &map, 6, 6, 0);
	assert(sync_count == 2);
	assert(synced_pa[0] == 0x100a && synced_len[0] == 2);
	assert(synced_pa[1] == 0x4008 && synced_len[1] == 4);
	assert(synced_va[1] == 0x10004008);

	/* A noncoherent segment outside the direct map fails before raw publish. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[0], 0x8000, 0x9000, 0x100, 0);
	direct_limit = 0x7fff;
	raw[0] = (bus_dma_segment_t){ .ds_addr = 0x8000, .ds_len = 8 };
	error = _bus_dmamap_load_raw(&tag, &map, raw, 1, 8, 0);
	assert(error == EINVAL && map.dm_mapsize == 0 && map.dm_nsegs == 0);
	assert(map._dm_buftype != _BUS_DMA_BUFTYPE_RAW);
	assert(sync_count == 0);

	/* The inclusive maximum address is valid for one byte; crossing wraps. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[0], UINT64_MAX, 0x9000, 1, _BUS_DMAMAP_COHERENT);
	map._dm_size = 8;
	raw[0] = (bus_dma_segment_t){ .ds_addr = UINT64_MAX, .ds_len = 1 };
	error = _bus_dmamap_load_raw(&tag, &map, raw, 1, 1, 0);
	assert(error == 0 && map.dm_mapsize == 1);
	reset_map(&map, mapped, &cookie);
	raw[0].ds_len = 2;
	error = _bus_dmamap_load_raw(&tag, &map, raw, 1, 2, 0);
	assert(error == EINVAL && map.dm_mapsize == 0 && map.dm_nsegs == 0);

	/* A short list must not publish more bytes than it contains. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[0], 0x1000, 0x9000, 0x100, 0);
	raw[0] = (bus_dma_segment_t){ .ds_addr = 0x1000, .ds_len = 8 };
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 1, 9, 0) == EINVAL);
	assert(map.dm_mapsize == 0 && map.dm_nsegs == 0);
	raw[0].ds_addr = 0x10fc;
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 1, 8, 0) == EINVAL);
	assert(map.dm_mapsize == 0 && map.dm_nsegs == 0);

	/* The last byte of the bus window is addressable. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[0], 0x1000, UINT64_MAX - 7, 8, 0);
	raw[0].ds_addr = 0x1000;
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 1, 8, 0) == 0);
	_bus_dmamap_sync_linear(&tag, &map, 7, 1, 0);
	assert(sync_count == 1 && synced_pa[0] == 0x1007);

	/* Adjacent bus windows need not be adjacent in CPU memory. */
	reset_map(&map, mapped, &cookie);
	range_init(&ranges[0], 0x1000, 0x9000, 8, 0);
	range_init(&ranges[1], 0x4000, 0x9008, 8, 0);
	raw[1] = (bus_dma_segment_t){ .ds_addr = 0x4000, .ds_len = 8 };
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 2, 16, 0) == 0);
	assert(map.dm_nsegs == 2);
	_bus_dmamap_sync_linear(&tag, &map, 7, 2, 0);
	assert(sync_count == 2 && synced_pa[0] == 0x1007);
	assert(synced_pa[1] == 0x4000);

	/* Split a long segment at the configured limit. Preserve map flags. */
	reset_map(&map, mapped, &cookie);
	map.dm_maxsegsz = 3;
	map._dm_flags |= 0x80;
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 1, 8, 0) == 0);
	assert(map.dm_nsegs == 3 && (map._dm_flags & 0x80) != 0);
	assert(mapped[0].ds_len == 3 && mapped[1].ds_len == 3);
	assert(mapped[2].ds_len == 2 && mapped[2].ds_addr == 0x9006);
	reset_map(&map, mapped, &cookie);
	map.dm_maxsegsz = 3;
	map._dm_segcnt = 2;
	assert(_bus_dmamap_load_raw(&tag, &map, raw, 1, 8, 0) == EFBIG);
	assert(map.dm_mapsize == 0 && map.dm_nsegs == 0);

	puts("raw bus_dma production fixture: PASS");
}

int
main(void)
{
	run_vectors();
	return 0;
}
