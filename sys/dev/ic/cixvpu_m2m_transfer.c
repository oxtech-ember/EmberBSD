/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <uvm/uvm_extern.h>
#include <uvm/uvm_aobj.h>
#include <dev/ic/cixvpu_m2m_mem.h>
#include <dev/ic/cixvpu_m2m_transfer.h>

static int
cixvpu_m2m_transfer(struct cixvpu_m2m_pool *pool,
    const struct cixvpu_ticket *ticket, void *data, size_t bytes,
    vm_prot_t prot)
{
	if (!cixvpu_queue_active_ticket(&pool->queue, ticket) ||
	    data == NULL || bytes == 0 || bytes > pool->sizeimage)
		return EINVAL;
	struct uvm_object *object = pool->objects[ticket->index];
	vsize_t size = round_page(bytes);
	vaddr_t address = 0;

	/* Map only existing object pages. The extra reference belongs to the
	 * map entry on success and is released by uvm_deallocate(). */
	uao_reference(object);
	int error = uvm_map(kernel_map, &address, size, object, 0, 0,
	    UVM_MAPFLAG(prot, prot, UVM_INH_NONE, UVM_ADV_SEQUENTIAL, 0));
	if (error) {
		uao_detach(object);
		return error;
	}
	error = uvm_map_pageable(kernel_map, address, address + size, false, 0);
	if (!error) {
		if (prot == UVM_PROT_READ)
			memcpy(data, (const void *)address, bytes);
		else
			memcpy((void *)address, data, bytes);
	}
	uvm_deallocate(kernel_map, address, size);
	return error;
}

int
cixvpu_m2m_read_input(struct cixvpu_m2m_mem *mem,
    const struct cixvpu_ticket *ticket, void *data, size_t bytes)
{
	if (bytes != mem->output.sizeimage)
		return EINVAL;
	return cixvpu_m2m_transfer(&mem->output, ticket, data, bytes, UVM_PROT_READ);
}

int
cixvpu_m2m_write_capture(struct cixvpu_m2m_mem *mem,
    const struct cixvpu_ticket *ticket, const void *data, size_t bytes)
{
	return cixvpu_m2m_transfer(&mem->capture, ticket, __UNCONST(data),
	    bytes, UVM_PROT_RW);
}
