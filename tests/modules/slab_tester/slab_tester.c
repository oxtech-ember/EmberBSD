/*	$NetBSD$	*/

/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 The aiBSD contributors.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHORS AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHORS OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/* Test LinuxKPI allocation contracts through the real kernel interfaces. */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include <machine/pmap.h>
#include <uvm/uvm_extern.h>

#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/vmalloc.h>

static kmutex_t run_lock;
static char result[256];
static struct sysctllog *clog;

static int
fail(char *why, size_t whylen, const char *message, size_t size,
    size_t offset)
{
	snprintf(why, whylen, "%s size %zu offset %zu", message, size, offset);
	return EINVAL;
}

static int
check_contiguous(const char *name, const void *ptr, size_t size, char *why,
    size_t whylen)
{
	paddr_t first, pa;
	size_t offset;

	if (ptr == NULL || size == 0)
		return fail(why, whylen, name, size, 0);
	/* The prefix can leave a partial page at each end. */
	for (offset = 0; offset < size; offset +=
	    PAGE_SIZE - (((vaddr_t)ptr + offset) & (PAGE_SIZE - 1))) {
		if (!pmap_extract(pmap_kernel(), (vaddr_t)ptr + offset, &pa))
			return fail(why, whylen, "unmapped", size, offset);
		if (offset == 0)
			first = pa;
		else if (pa != first + offset)
			return fail(why, whylen, "noncontiguous", size, offset);
	}
	return 0;
}

static int
check_pattern(const void *ptr, size_t size, unsigned int seed, char *why,
    size_t whylen)
{
	volatile const uint8_t *bytes = ptr;
	size_t i;

	for (i = 0; i < size; i++) {
		if (bytes[i] != (uint8_t)(i * 37U + seed))
			return fail(why, whylen, "data mismatch", size, i);
	}
	return 0;
}

static void
fill_pattern(void *ptr, size_t size, unsigned int seed)
{
	volatile uint8_t *bytes = ptr;
	size_t i;

	for (i = 0; i < size; i++)
		bytes[i] = (uint8_t)(i * 37U + seed);
}

static int
check_zero(const void *ptr, size_t size, char *why, size_t whylen)
{
	volatile const uint8_t *bytes = ptr;
	size_t i;

	for (i = 0; i < size; i++) {
		if (bytes[i] != 0)
			return fail(why, whylen, "not zero", size, i);
	}
	return 0;
}

static int
test_kmalloc_size(size_t size, char *why, size_t whylen)
{
	void *ptr;
	int error;

	ptr = kmalloc(size, GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kmalloc failed", size, 0);
	if (ksize(ptr) != size) {
		error = fail(why, whylen, "wrong payload size", size, ksize(ptr));
		goto out;
	}
	error = check_contiguous("kmalloc noncontiguous", ptr, size, why,
	    whylen);
	if (error != 0)
		goto out;
	fill_pattern(ptr, size, 0x39);
	error = check_pattern(ptr, size, 0x39, why, whylen);
out:
	kfree(ptr);
	return error;
}

static int
test_zero_and_realloc(char *why, size_t whylen)
{
	const size_t oldsize = PAGE_SIZE + 1;
	const size_t newsize = oldsize + 2 * PAGE_SIZE + 17;
	void *ptr, *newptr;
	int error;

	ptr = kzalloc(260 * 1024, GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kzalloc failed", 260 * 1024, 0);
	error = check_zero(ptr, 260 * 1024, why, whylen);
	if (error == 0) {
		fill_pattern(ptr, 260 * 1024, 0x51);
		error = check_pattern(ptr, 260 * 1024, 0x51, why, whylen);
	}
	kfree(ptr);
	if (error != 0)
		return error;

	ptr = kmalloc(oldsize, GFP_KERNEL | __GFP_ZERO);
	if (ptr == NULL)
		return fail(why, whylen, "zero kmalloc failed", oldsize, 0);
	error = check_zero(ptr, oldsize, why, whylen);
	if (error != 0) {
		kfree(ptr);
		return error;
	}
	fill_pattern(ptr, oldsize, 0x72);
	newptr = krealloc(ptr, SIZE_MAX, GFP_KERNEL);
	if (newptr != NULL) {
		kfree(newptr);
		return fail(why, whylen, "krealloc overflow", SIZE_MAX, 0);
	}
	/* A failed resize leaves the old payload available for this retry. */
	newptr = krealloc(ptr, newsize, GFP_KERNEL | __GFP_ZERO);
	if (newptr == NULL) {
		kfree(ptr);
		return fail(why, whylen, "krealloc failed", newsize, 0);
	}
	error = check_pattern(newptr, oldsize, 0x72, why, whylen);
	if (error == 0)
		error = check_zero((char *)newptr + oldsize, newsize - oldsize,
		    why, whylen);
	if (error == 0)
		error = check_contiguous("krealloc noncontiguous", newptr,
		    newsize, why, whylen);
	kfree(newptr);
	return error;
}

static int
test_vm_allocators(char *why, size_t whylen)
{
	const size_t size = 260 * 1024;
	void *ptr;
	int error;

	ptr = kvmalloc(size, GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kvmalloc failed", size, 0);
	fill_pattern(ptr, size, 0x23);
	error = check_pattern(ptr, size, 0x23, why, whylen);
	kvfree(ptr);
	if (error != 0)
		return error;

	ptr = kmalloc(size, GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kmalloc for kvfree failed", size, 0);
	error = check_contiguous("kvfree kmalloc noncontiguous", ptr, size,
	    why, whylen);
	kvfree(ptr);
	if (error != 0)
		return error;

	ptr = vmalloc(size);
	if (ptr == NULL)
		return fail(why, whylen, "vmalloc failed", size, 0);
	fill_pattern(ptr, size, 0x45);
	error = check_pattern(ptr, size, 0x45, why, whylen);
	kvfree(ptr);
	if (error != 0)
		return error;
	ptr = vmalloc(size);
	if (ptr == NULL)
		return fail(why, whylen, "second vmalloc failed", size, 0);
	fill_pattern(ptr, size, 0x62);
	error = check_pattern(ptr, size, 0x62, why, whylen);
	vfree(ptr);
	if (error != 0)
		return error;

	ptr = kvzalloc(size, GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kvzalloc failed", size, 0);
	error = check_zero(ptr, size, why, whylen);
	kvfree(ptr);
	if (error != 0)
		return error;

	ptr = kcalloc(257, sizeof(uint32_t), GFP_KERNEL);
	if (ptr == NULL)
		return fail(why, whylen, "kcalloc failed", 257, 0);
	error = check_zero(ptr, 257 * sizeof(uint32_t), why, whylen);
	kfree(ptr);
	if (error != 0)
		return error;

	ptr = kmalloc(0, GFP_KERNEL);
	if (ksize(ptr) != 0) {
		kfree(ptr);
		return fail(why, whylen, "zero length", 0, 0);
	}
	kfree(ptr);
	if (kmalloc_array(SIZE_MAX, 2, GFP_KERNEL) != NULL)
		return fail(why, whylen, "kmalloc_array overflow", SIZE_MAX, 0);
	if (kcalloc(SIZE_MAX, 2, GFP_KERNEL) != NULL)
		return fail(why, whylen, "kcalloc overflow", SIZE_MAX, 0);
	if (kvmalloc_array(SIZE_MAX, 2, GFP_KERNEL) != NULL)
		return fail(why, whylen, "kvmalloc_array overflow", SIZE_MAX, 0);
	if (kvcalloc(SIZE_MAX, 2, GFP_KERNEL) != NULL)
		return fail(why, whylen, "kvcalloc overflow", SIZE_MAX, 0);
	return 0;
}

static int
test_atomic_large(char *why, size_t whylen)
{
	const size_t size = 260 * 1024;
	void *ptr;
	int error;

	ptr = kmalloc(size, GFP_ATOMIC);
	if (ptr == NULL)
		return 0;
	error = check_contiguous("atomic kmalloc noncontiguous", ptr, size,
	    why, whylen);
	if (error == 0) {
		fill_pattern(ptr, size, 0x96);
		error = check_pattern(ptr, size, 0x96, why, whylen);
	}
	kfree(ptr);
	return error;
}

static int
run_test(void)
{
	static const size_t sizes[] = {
		1, PAGE_SIZE - sizeof(struct linux_malloc),
		PAGE_SIZE - 1, PAGE_SIZE, PAGE_SIZE + 1, 260 * 1024
	};
	char why[192];
	size_t i;
	int error;

	for (i = 0; i < __arraycount(sizes); i++) {
		error = test_kmalloc_size(sizes[i], why, sizeof(why));
		if (error != 0)
			goto fail;
	}
	error = test_zero_and_realloc(why, sizeof(why));
	if (error != 0)
		goto fail;
	error = test_vm_allocators(why, sizeof(why));
	if (error != 0)
		goto fail;
	error = test_atomic_large(why, sizeof(why));
	if (error != 0)
		goto fail;
	strlcpy(result, "ok", sizeof(result));
	return 0;
fail:
	snprintf(result, sizeof(result), "%s", why);
	return error;
}

static int
sysctl_run(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int value = 0;
	int error;

	node.sysctl_data = &value;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (value != 1)
		return EINVAL;
	mutex_enter(&run_lock);
	error = run_test();
	mutex_exit(&run_lock);
	return error;
}

MODULE(MODULE_CLASS_MISC, slab_tester, "drmkms_linux");

static int
slab_tester_modcmd(modcmd_t cmd, void *arg __unused)
{
	const struct sysctlnode *rnode;
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		mutex_init(&run_lock, MUTEX_DEFAULT, IPL_NONE);
		strlcpy(result, "not run", sizeof(result));
		error = sysctl_createv(&clog, 0, NULL, &rnode,
		    CTLFLAG_PERMANENT, CTLTYPE_NODE, "slab_test",
		    SYSCTL_DESCR("LinuxKPI allocation contract test"),
		    NULL, 0, NULL, 0, CTL_KERN, CTL_CREATE, CTL_EOL);
		if (error == 0)
			error = sysctl_createv(&clog, 0, &rnode, NULL,
			    CTLFLAG_PERMANENT | CTLFLAG_READWRITE,
			    CTLTYPE_INT, "run", SYSCTL_DESCR("Run the test"),
			    sysctl_run, 0, NULL, 0, CTL_CREATE, CTL_EOL);
		if (error == 0)
			error = sysctl_createv(&clog, 0, &rnode, NULL,
			    CTLFLAG_PERMANENT, CTLTYPE_STRING, "result",
			    SYSCTL_DESCR("Test result"), NULL, 0, result,
			    sizeof(result), CTL_CREATE, CTL_EOL);
		if (error != 0) {
			sysctl_teardown(&clog);
			mutex_destroy(&run_lock);
		}
		return error;
	case MODULE_CMD_FINI:
		sysctl_teardown(&clog);
		mutex_destroy(&run_lock);
		return 0;
	default:
		return ENOTTY;
	}
}
