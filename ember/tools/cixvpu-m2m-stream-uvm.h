/* SPDX-License-Identifier: BSD-2-Clause */
/* User-process stand-in for the UVM object lifetime in the CPU contract. */
#ifndef CIXVPU_TEST_UVM_H
#define CIXVPU_TEST_UVM_H
#include <sys/types.h>
#include <sys/param.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef size_t vsize_t;
struct uvm_object { unsigned int uo_refs; };
#define atomic_load_relaxed(p) (*(p))
#ifndef PAGE_MASK
#define PAGE_MASK 4095U
#endif
#ifndef round_page
#define round_page(n) (((n) + PAGE_MASK) & ~(size_t)PAGE_MASK)
#endif

static inline struct uvm_object *
uao_create(size_t size, int flags)
{
	struct uvm_object *obj = malloc(sizeof(*obj));
	assert(obj != NULL && size != 0 && flags == 0);
	obj->uo_refs = 1;
	return obj;
}
static inline void
uao_reference(struct uvm_object *obj)
{
	assert(obj->uo_refs > 0);
	obj->uo_refs++;
}
static inline void
uao_detach(struct uvm_object *obj)
{
	assert(obj->uo_refs > 0);
	if (--obj->uo_refs == 0)
		free(obj);
}
#endif
