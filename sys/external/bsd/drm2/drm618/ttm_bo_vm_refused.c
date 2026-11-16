/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: include/drm/ttm/ttm_bo.h (MIT) and the use of the calls in
 * dist618/drm/i915/gem/i915_gem_ttm.c; the GPL original was not read.
 *
 * The fault handlers of TTM that Linux hangs on a vm_area_struct (ttm_bo_vm.c).  The user mapping
 * of a TTM object here is the uvm pager of ttm_bo_vm_bsd.c, which does not take these calls, and
 * the 6.18 driver that calls them (lmem, discrete cards) is not on this system: a fault is answered
 * with SIGBUS and an access with -EOPNOTSUPP, one record on the console each (drm618_refused.h).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <linux/errno.h>
#include <linux/mm.h>

#include <drm/ttm/ttm_bo.h>

#include <drm618_refused.h>

vm_fault_t
ttm_bo_vm_reserve(struct ttm_buffer_object *bo __unused, struct vm_fault *vmf __unused)
{

	DRM618_REFUSE("the faults of a TTM object go through the uvm pager");
	return VM_FAULT_SIGBUS;
}

vm_fault_t
ttm_bo_vm_fault_reserved(struct vm_fault *vmf __unused, pgprot_t prot __unused,
    pgoff_t num_prefault __unused)
{

	DRM618_REFUSE("the faults of a TTM object go through the uvm pager");
	return VM_FAULT_SIGBUS;
}

vm_fault_t
ttm_bo_vm_dummy_page(struct vm_fault *vmf __unused, pgprot_t prot __unused)
{

	DRM618_REFUSE("the faults of a TTM object go through the uvm pager");
	return VM_FAULT_SIGBUS;
}

int
ttm_bo_vm_access(struct vm_area_struct *vma __unused, unsigned long addr __unused,
    void *buf __unused, int len __unused, int write __unused)
{

	DRM618_REFUSE("no access to a TTM object through a user mapping");
	return -EOPNOTSUPP;
}
