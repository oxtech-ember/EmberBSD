/*
 * Copyright (c) 2026 The aiBSD contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Adapted from aiBSD t_uncached. Exercise both views of the same page.
 * QEMU can keep the views coherent even without cache maintenance.
 */

#include <sys/cdefs.h>

#include <sys/param.h>
#include <sys/types.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <uvm/uvm.h>

#define	NPAGES		16
#define	NWORDS		(PAGE_SIZE / sizeof(uint32_t))

enum how {
	HOW_KENTER,		/* pmap_kenter_pa / pmap_kremove */
	HOW_ENTER,		/* pmap_enter / pmap_remove */
	HOW_PAGE_PROTECT,	/* pmap_enter / pmap_page_protect(NONE) */
};

static uint32_t
pattern(u_int seed, u_int page, u_int word)
{

	return (seed * 0x9e3779b9u) ^ (page << 20) ^ word ^ 0x5a5a0000u;
}

/*
 * The first word of a page that differs from the pattern, or -1.
 */
static long
mismatch(volatile const uint32_t *p, u_int seed, u_int page)
{

	for (u_int i = 0; i < NWORDS; i++) {
		if (p[i] != pattern(seed, page, i))
			return i;
	}
	return -1;
}

static void
fill(volatile uint32_t *p, u_int seed, u_int page)
{

	for (u_int i = 0; i < NWORDS; i++)
		p[i] = pattern(seed, page, i);
}

static int
map_uncached(enum how how, vaddr_t va, struct vm_page *pg, u_int flags)
{
	const paddr_t pa = VM_PAGE_TO_PHYS(pg);
	const vm_prot_t prot = VM_PROT_READ | VM_PROT_WRITE;
	int error = 0;

	switch (how) {
	case HOW_KENTER:
		pmap_kenter_pa(va, pa, prot, flags);
		break;
	case HOW_ENTER:
	case HOW_PAGE_PROTECT:
		error = pmap_enter(pmap_kernel(), va, pa, prot,
		    prot | PMAP_WIRED | PMAP_CANFAIL | flags);
		break;
	}
	pmap_update(pmap_kernel());
	return error;
}

static void
unmap_uncached(enum how how, vaddr_t va, struct vm_page *pg)
{

	switch (how) {
	case HOW_KENTER:
		pmap_kremove(va, PAGE_SIZE);
		break;
	case HOW_ENTER:
		pmap_remove(pmap_kernel(), va, va + PAGE_SIZE);
		break;
	case HOW_PAGE_PROTECT:
		pmap_page_protect(pg, VM_PROT_NONE);
		break;
	}
	pmap_update(pmap_kernel());
}

static int
run_one(enum how how, u_int flags, const char *what)
{
	struct vm_page *pgs[NPAGES];
	vaddr_t cva, uva;
	int error = 0;
	u_int i;

	/*
	 * Cacheable views through pmap_kenter_pa: no direct map is needed,
	 * and pmap_page_protect leaves them alone.
	 */
	cva = uvm_km_alloc(kernel_map, NPAGES * PAGE_SIZE, 0,
	    UVM_KMF_VAONLY | UVM_KMF_WAITVA);
	uva = uvm_km_alloc(kernel_map, NPAGES * PAGE_SIZE, 0,
	    UVM_KMF_VAONLY | UVM_KMF_WAITVA);
	for (i = 0; i < NPAGES; i++) {
		pgs[i] = uvm_pagealloc(NULL, 0, NULL, UVM_PGA_ZERO);
		if (pgs[i] == NULL) {
			while (i > 0)
				uvm_pagefree(pgs[--i]);
			error = ENOMEM;
			goto out;
		}
	}
	for (i = 0; i < NPAGES; i++) {
		pmap_kenter_pa(cva + i * PAGE_SIZE, VM_PAGE_TO_PHYS(pgs[i]),
		    VM_PROT_READ | VM_PROT_WRITE, 0);
	}
	pmap_update(pmap_kernel());

	/*
	 * 1. Data stored through the cacheable view, likely still in dirty
	 * lines, is what the uncached view reads once it is entered.
	 */
	for (i = 0; i < NPAGES; i++)
		fill((uint32_t *)(cva + i * PAGE_SIZE), 1, i);
	for (i = 0; i < NPAGES; i++) {
		error = map_uncached(how, uva + i * PAGE_SIZE, pgs[i], flags);
		if (error) {
			while (i > 0) {
				i--;
				unmap_uncached(how, uva + i * PAGE_SIZE, pgs[i]);
			}
			goto release;
		}
	}
	for (i = 0; i < NPAGES; i++) {
		const long w = mismatch((uint32_t *)(uva + i * PAGE_SIZE),
		    1, i);
		if (w >= 0) {
			printf("%s: uncached page %u word %ld: "
			    "read %#x, expected %#x\n", what, i, w,
			    ((uint32_t *)(uva + i * PAGE_SIZE))[w],
			    pattern(1, i, w));
			error = EIO;
			break;
		}
	}

	/*
	 * 2. Lines of the old contents loaded through the cacheable view
	 * while the page is mapped uncached (as speculation may) are gone
	 * once the uncached mapping is removed: the cacheable view reads
	 * what was stored through the uncached one.  Checked whatever 1
	 * found, so that each check fails on its own.
	 */
	{
		volatile uint32_t sink = 0;

		for (i = 0; i < NPAGES; i++) {
			const uint32_t *c = (uint32_t *)(cva + i * PAGE_SIZE);
			for (u_int j = 0; j < NWORDS; j += 4)
				sink += c[j];
		}
		(void)sink;
		for (i = 0; i < NPAGES; i++)
			fill((uint32_t *)(uva + i * PAGE_SIZE), 2, i);
	}
	for (i = 0; i < NPAGES; i++)
		unmap_uncached(how, uva + i * PAGE_SIZE, pgs[i]);
	for (i = 0; i < NPAGES; i++) {
		const long w = mismatch((uint32_t *)(cva + i * PAGE_SIZE),
		    2, i);
		if (w >= 0) {
			printf("%s: cached page %u word %ld: "
			    "read %#x, expected %#x\n", what, i, w,
			    ((uint32_t *)(cva + i * PAGE_SIZE))[w],
			    pattern(2, i, w));
			error = EIO;
			break;
		}
	}

	/*
	 * The last stores are cacheable, so that a line still in a cache
	 * is the newest copy whatever the pmap did.
	 */
	for (i = 0; i < NPAGES; i++)
		memset((void *)(cva + i * PAGE_SIZE), 0, PAGE_SIZE);
release:
	pmap_kremove(cva, NPAGES * PAGE_SIZE);
	pmap_update(pmap_kernel());
	for (i = 0; i < NPAGES; i++)
		uvm_pagefree(pgs[i]);
out:
	uvm_km_free(kernel_map, cva, NPAGES * PAGE_SIZE, UVM_KMF_VAONLY);
	uvm_km_free(kernel_map, uva, NPAGES * PAGE_SIZE, UVM_KMF_VAONLY);
	return error;
}

MODULE(MODULE_CLASS_MISC, uncached_tester, NULL);

static int
uncached_tester_modcmd(modcmd_t cmd, void *arg)
{
	static const struct {
		enum how how;
		u_int flags;
		const char *what;
	} tests[] = {
		{ HOW_KENTER, PMAP_NOCACHE, "kenter_nocache" },
		{ HOW_KENTER, PMAP_WRITE_COMBINE, "kenter_wc" },
		{ HOW_ENTER, PMAP_NOCACHE, "enter_nocache" },
		{ HOW_ENTER, PMAP_WRITE_COMBINE, "enter_wc" },
		{ HOW_PAGE_PROTECT, PMAP_WRITE_COMBINE, "page_protect_wc" },
	};
	int error = 0;

	switch (cmd) {
	case MODULE_CMD_INIT:
		for (size_t i = 0; i < __arraycount(tests); i++) {
			int rc = run_one(tests[i].how, tests[i].flags,
			    tests[i].what);
			if (rc != 0)
				error = rc;
		}
		return error;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
