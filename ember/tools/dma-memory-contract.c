/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. Test real FDT and UVM code with eight pages. */
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef unsigned long paddr_t, bus_addr_t, bus_size_t, psize_t;
typedef unsigned int u_int;
typedef int uvm_physseg_t;
struct fdt_node { int n_phandle; };
struct fdt_dma_range { paddr_t dr_sysbase; bus_addr_t dr_busbase; bus_size_t dr_len; };
typedef struct fdt_dma_range *bus_dma_tag_t;
struct pglist { unsigned bits; };
struct vm_page { int i; unsigned flags; };
static struct vm_page pages[8];

static int length, width;
static bool reject_tag;
static size_t outstanding;
static unsigned char cells[24];
static struct fdt_dma_range result[2];
static unsigned long hint;
static unsigned mask;
static struct { int npages, wired; } uvmexp = { 8, 0 };

#define KM_SLEEP 1
#define KASSERT(x) assert(x)
#define KDASSERT(x) assert(x)
#define KASSERTMSG(x, ...) assert(x)
#define OF_parent(n) ((n) - 1)
#define fdtbus_get_addr_cells(n) (width)
#define fdtbus_get_size_cells(n) 1
#define PAGE_SHIFT 12
#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define atop(x) ((x) >> PAGE_SHIFT)
#define roundup2(x, n) (((x) + (n) - 1) & ~((n) - 1))
#define round_page(x) roundup2(x, PAGE_SIZE)
#define MAX(x,y) ((x) > (y) ? (x) : (y))
#define ulmax(x,y) MAX((unsigned long)(x), (unsigned long)(y))
#define ulmin(x,y) ((unsigned long)(x) < (unsigned long)(y) ? (x) : (y))
#define cpu_intr_p() false
#define cpu_softintr_p() false
#define TAILQ_INIT(q) ((q)->bits = 0)
#define TAILQ_REMOVE(q, pg, f) ((q)->bits &= ~(1U << (pg)->i))
#define TAILQ_INSERT_TAIL(q, pg, f) ((q)->bits |= 1U << (pg)->i)
#define PG_PGLCA 1U
#define STAT_INCR(v) ((void)0)
#define uvm_physseg_get_first() 0
#define uvm_physseg_get_next(s) ((s) + 1)
#define uvm_physseg_valid_p(s) ((s) == 0)
#define uvm_physseg_get_start(s) ((unsigned long)(s))
#define uvm_physseg_get_avail_start(s) uvm_physseg_get_start(s)
#define uvm_physseg_get_avail_end(s) 8UL
#define uvm_physseg_get_start_hint(s) hint
#define uvm_physseg_set_start_hint(s,n) (hint = (n))
#define uvm_physseg_get_pg(s,i) (&pages[i])
#define VM_PAGE_IS_FREE(pg) ((mask >> (pg)->i) & 1)
#define uvm_pgflcache_pause() ((void)0)
#define uvm_pgflcache_resume() ((void)0)
/* At the reserve threshold, neither allocator has pages available. */
#define uvm_pglistalloc_simple(...) ENOMEM
#define uvm_pglistalloc_contig(n,l,h,a,b,r,w,p,waited) \
	((void)(h), (void)(w), assert(*(p) == 0 && !*(waited)), ENOMEM)

/* Use a fixed clock for the failed contiguous allocation. */
#define SDT_PROBE3(...) ((void)0)
#define SDT_PROBE4(...) ((void)0)
#define nanouptime(t) (*(t) = (struct timespec){ 1, 0 })
#ifndef timespecsub
#define timespecsub(a,b,r) \
	(*(r) = (struct timespec){ (a)->tv_sec - (b)->tv_sec, \
	    (a)->tv_nsec - (b)->tv_nsec })
#endif

static unsigned int contig_failures;

static void
uvm_contig_account(int num, int error, int path, uint64_t ns, int waitok,
    bool waited)
{

	assert(num == 2 && !waitok && !waited);
	assert(error == ENOMEM && path == 0 && ns == 0);
	contig_failures++;
}

static void
uvm_pglist_add(struct vm_page *pg, struct pglist *list)
{
	assert(pg->i >= 0 && pg->i < 8 && VM_PAGE_IS_FREE(pg));
	list->bits |= 1U << pg->i;
}

static const uint8_t *
fdtbus_get_prop(int node, const char *name, int *len)
{
	assert(strcmp(name, "dma-ranges") == 0);
	*len = node == 2 ? length : 12;
	return *len < 0 ? NULL : cells;
}

static uint64_t
fdtbus_get_cells(const uint8_t *p, int n)
{
	uint64_t v = 0;

	assert(n >= 0 && n <= 2);
	for (int i = 0; i < 4 * n; i++)
		v = (v << 8) | p[i];
	return v;
}

static void *
kmem_alloc(size_t size, int flags)
{
	assert(size && flags == KM_SLEEP && outstanding == 0);
	outstanding = size;
	return malloc(size);
}

static void
kmem_free(void *p, size_t size)
{
	assert(p && size && size == outstanding);
	outstanding = 0;
	free(p);
}

static bus_dma_tag_t
fdtbus_dma_tag_create(int node, const struct fdt_dma_range *r, u_int n)
{
	assert(node == 3 && n <= 2);
	if (reject_tag)
		return NULL;
	memset(result, 0, sizeof(result));
	if (n)
		memcpy(result, r, n * sizeof(*r));
	return result;
}

static struct fdt_dma_range fdtbus_dma_tag;

static int
bus_dmatag_subregion(bus_dma_tag_t tag, bus_addr_t low, bus_addr_t high,
    bus_dma_tag_t *subtag, int flags)
{
	assert(tag == &fdtbus_dma_tag && flags == 0);
	assert(low == 1 && high == 3);
	if (reject_tag)
		return ENOMEM;
	*subtag = result;
	return 0;
}

#include "functions.h"

static void
check_mips(void)
{
	struct fdt_dma_range r = { 1, 1, 3 };

	assert(mips_tag_create(3, NULL, 0) == &fdtbus_dma_tag);
	assert(mips_tag_create(3, &r, 1) == result);
	reject_tag = true;
	assert(mips_tag_create(3, &r, 1) == NULL);
	reject_tag = false;
	assert(mips_tag_create(3, result, 2) == NULL);
	r.dr_busbase = 2;
	assert(mips_tag_create(3, &r, 1) == NULL);
}

static void
check_fdt(void)
{
	struct fdt_node node = { 3 };

	width = 1;
	cells[3] = 1;
	cells[7] = 2;
	cells[11] = 3;
	cells[23] = 4;
	length = 24;
	assert(fdt_get_dma_tag(&node) == result);
	assert(outstanding == 0 && result[1].dr_len == 4);
	assert(result[0].dr_sysbase == 2 && result[0].dr_busbase == 1);
	reject_tag = true;
	assert(fdt_get_dma_tag(&node) == NULL && !outstanding);
	reject_tag = false;
	length = -1;
	assert(fdt_get_dma_tag(&node) == result && result[0].dr_len == 0);
	length = 0;
	assert(fdt_get_dma_tag(&node) == result && result[0].dr_len == 3);
	for (length = 1; length < 24; length++) {
		if (length != 12)
			assert(fdt_get_dma_tag(&node) == NULL);
	}
	length = 24;
	cells[23] = 0;
	assert(fdt_get_dma_tag(&node) == NULL && !outstanding);
	width = 3;
	assert(fdt_get_dma_tag(&node) == NULL && !outstanding);
	width = 2;
	length = 20;
	memset(cells, 0, sizeof(cells));
	memset(cells + 8 - sizeof(bus_addr_t), 0xff, sizeof(bus_addr_t));
	cells[19] = 2;
	assert(fdt_get_dma_tag(&node) == NULL && !outstanding);
	cells[19] = 1;
	assert(fdt_get_dma_tag(&node) == result && !outstanding);
	assert(result[0].dr_busbase == (bus_addr_t)-1);
}

/* A run takes free pages and, when the caller holds some, those too. */
static void
check_pages(int n, int align, int boundary, int low, int high, unsigned held)
{
	struct pglist list = { 0 }, keep = { held };
	const unsigned usable = mask | held;
	unsigned taken;
	bool possible = false, correct = false;
	int got;

	for (int i = 0; i < 8; i++)
		pages[i] = (struct vm_page){ i, (held >> i) & 1 ? PG_PGLCA : 0 };
	got = uvm_pglistalloc_c_ps(0, n, low * PAGE_SIZE, high * PAGE_SIZE,
	    align * PAGE_SIZE, boundary * PAGE_SIZE, &list,
	    held ? &keep : NULL);
	for (int i = low; i + n <= high; i++) {
		unsigned run = ((1U << n) - 1) << i;
		if (i % align || (run & usable) != run)
			continue;
		if (boundary && i / boundary != (i + n - 1) / boundary)
			continue;
		possible = true;
		if (list.bits == run)
			correct = true;
	}
	assert(got == (possible ? n : 0));
	assert(got ? correct : list.bits == 0);
	/* Exactly the held pages of the run left the held list. */
	taken = got ? held & list.bits : 0;
	assert(keep.bits == (held & ~taken));
	for (int i = 0; i < 8; i++)
		assert(pages[i].flags ==
		    ((keep.bits >> i) & 1 ? PG_PGLCA : 0));
}

int
main(void)
{
	struct pglist list;
	int error;

	check_fdt();
	check_mips();
	for (int n = 2; n <= 8; n++)
		for (int a = 1; a <= 8; a *= 2)
			for (int b = 0; b <= 8; b = b ? 2 * b : 2)
				for (mask = 0; mask < 256; mask++)
					for (int h = 0; h <= 8; h++) {
						if (b && b < n)
							continue;
						for (int k = 0; k < 3; k++) {
							const unsigned held = ~mask &
							    (k == 0 ? 0 : k == 1 ?
							    0xffu : 0x5au);
							hint = h;
							check_pages(n, a, b,
							    0, 8, held);
							hint = h;
							check_pages(n, a, b,
							    1, 7, held);
						}
					}
	list.bits = 1;
	error = uvm_pglistalloc(PAGE_SIZE, (paddr_t)-1, (paddr_t)-1,
	    PAGE_SIZE, 0, &list, 1, 1);
	assert(error == EINVAL && !list.bits);
	for (int nseg = 1; nseg <= 2; nseg++) {
		error = uvm_pglistalloc(2 * PAGE_SIZE, 8 * PAGE_SIZE,
		    10 * PAGE_SIZE, PAGE_SIZE, 0, &list, nseg, 1);
		assert(error == EINVAL);
		error = uvm_pglistalloc(2 * PAGE_SIZE, 0, 8 * PAGE_SIZE,
		    PAGE_SIZE, 0, &list, nseg, 0);
		assert(error == ENOMEM);
	}
	/* More than the machine has: fail before any search. */
	error = uvm_pglistalloc(9 * PAGE_SIZE, 0, 8 * PAGE_SIZE,
	    PAGE_SIZE, 0, &list, 1, 1);
	assert(error == ENOMEM);
	assert(contig_failures == 1);
	puts("FDT DMA ranges and UVM page allocation passed");
	return 0;
}
