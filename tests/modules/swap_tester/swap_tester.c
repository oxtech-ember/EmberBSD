/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD, AI-assisted. Exercise both aiBSD swap slot fixes. */

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <uvm/uvm.h>

MODULE(MODULE_CLASS_MISC, swap_tester, NULL);

static int
test_slots(void)
{
	struct uvm_object *obj = uao_create(3 * PAGE_SIZE, 0);
	int error, n = 2, slot;

	/* Keep page 1 resident. Neither slot needs a disk read. */
	error = uvm_obj_wirepages(obj, PAGE_SIZE, 2 * PAGE_SIZE, NULL);
	if (error)
		goto out;
	slot = uvm_swap_alloc(&n, false);
	if (slot == 0) {
		error = ENOSPC;
		goto unwire;
	}
	rw_enter(obj->vmobjlock, RW_WRITER);
	uao_set_swslot(obj, 1, slot);
	uao_set_swslot(obj, 2, slot + 1);
	atomic_inc_uint(&uvmexp.swpgonly);	/* Page 2 only. */
	rw_exit(obj->vmobjlock);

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
		rw_exit(obj->vmobjlock);
		uvm_obj_unwirepages(obj, PAGE_SIZE, 2 * PAGE_SIZE);
	}
unwire:
	uvm_obj_unwirepages(obj, PAGE_SIZE, 2 * PAGE_SIZE);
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
