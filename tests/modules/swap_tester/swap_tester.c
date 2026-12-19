/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. Exercise swap I/O and slot ownership. */

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <uvm/uvm.h>

MODULE(MODULE_CLASS_MISC, swap_tester, NULL);

static bool
page_filled(struct vm_page *pg, unsigned char value)
{
	const unsigned char *data;
	struct vm_page *copy;
	vaddr_t va;
	size_t i;

	/* The pager map takes busy pages only. Check a busy copy. */
	copy = uvm_pagealloc(NULL, 0, NULL, 0);
	if (copy == NULL)
		return false;
	uvm_pagecopy(pg, copy);
	va = uvm_pagermapin(&copy, 1, UVMPAGER_MAPIN_WAITOK);
	data = (const unsigned char *)va;
	for (i = 0; i < PAGE_SIZE && data[i] == value; i++)
		continue;
	uvm_pagermapout(va, 1);
	uvm_pagefree(copy);
	return i == PAGE_SIZE;
}

static int
test_slots(void)
{
	struct uvm_object *obj;
	struct vm_page *loan, *pg, *pgs[2];
	vaddr_t va;
	int error, i, n = __arraycount(pgs), slot;

	slot = uvm_swap_alloc(&n, false);
	if (slot == 0)
		return ENOSPC;

	/* Write both slots. The loan will read back page 1. */
	for (i = 0; i < n; i++) {
		pgs[i] = uvm_pagealloc(NULL, 0, NULL, UVM_PGA_ZERO);
		if (pgs[i] == NULL)
			break;
	}
	error = i == n ? 0 : ENOMEM;
	if (error == 0) {
		/* Distinct bytes show which slot is read back. */
		va = uvm_pagermapin(pgs, n,
		    UVMPAGER_MAPIN_WAITOK | UVMPAGER_MAPIN_READ);
		memset((void *)va, 0x5a, PAGE_SIZE);
		memset((void *)(va + PAGE_SIZE), 0xa5, PAGE_SIZE);
		uvm_pagermapout(va, n);
		error = uvm_swap_put(slot, pgs, n, PGO_SYNCIO);
	}
	while (i > 0)
		uvm_pagefree(pgs[--i]);
	if (error) {
		uvm_swap_free(slot, n);
		return error;
	}

	obj = uao_create(3 * PAGE_SIZE, 0);
	rw_enter(obj->vmobjlock, RW_WRITER);
	uao_set_swslot(obj, 1, slot);
	uao_set_swslot(obj, 2, slot + 1);
	atomic_add_int(&uvmexp.swpgonly, n);
	rw_exit(obj->vmobjlock);

	/* Wiring must leave the borrower with the original page. */
	error = uvm_loanuobjpages(obj, PAGE_SIZE, 1, &loan);
	if (error)
		goto out;
	error = uvm_obj_wirepages(obj, PAGE_SIZE, 2 * PAGE_SIZE, NULL);
	if (error == 0) {
		rw_enter(obj->vmobjlock, RW_WRITER);
		if (uao_find_swslot(obj, 1) != 0 ||
		    uao_find_swslot(obj, 2) != slot + 1) {
			printf("wiring page 1 released the wrong swap slot\n");
			error = EIO;
		}
		uao_dropswap_range(obj, 2, 3);
		/* Clear any stale entry before detach can free it again. */
		if (uao_set_swslot(obj, 2, 0) != 0) {
			printf("page 2 still refers to a freed swap slot\n");
			error = EIO;
		}
		pg = uvm_pagelookup(obj, PAGE_SIZE);
		rw_exit(obj->vmobjlock);
		if (pg == loan || !page_filled(loan, 0x5a)) {
			printf("wiring page 1 did not keep the loaned copy\n");
			error = EIO;
		}
		if (pg == NULL || !page_filled(pg, 0x5a)) {
			printf("page 1 did not read back its swap slot\n");
			error = EIO;
		}
		uvm_obj_unwirepages(obj, PAGE_SIZE, 2 * PAGE_SIZE);
	}
	uvm_unloan(&loan, 1, UVM_LOAN_TOPAGE);
out:
	uao_detach(obj);
	return error;
}

static int
swap_tester_modcmd(modcmd_t cmd, void *arg)
{
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		/* Keep swapctl from removing the backing store mid-test. */
		swapsys_lock(RW_READER);
		error = test_slots();
		swapsys_unlock();
		return error;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
