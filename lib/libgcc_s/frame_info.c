/*	SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 The EmberBSD Project contributors.
 * Developed with AI assistance.
 */

/*
 * The GCC frame registration interface. The argument is a whole .eh_frame
 * section, or a NULL terminated table of sections. LLVM libunwind registers
 * sections for the copy of the unwinder in this library.
 *
 * The caller gives storage for "struct object" of the GCC ABI, which has room
 * for six pointers. The registry uses it until the deregistration.
 */

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

void __unw_add_dynamic_eh_frame_section(uintptr_t);
void __unw_remove_dynamic_eh_frame_section(uintptr_t);

struct frame_object {
	const void *begin;
	struct frame_object *next;
	int table;
};

static struct frame_object *frame_objects;
static atomic_flag frame_lock = ATOMIC_FLAG_INIT;

void __register_frame_info_bases(const void *, void *, void *, void *);
void __register_frame_info(const void *, void *);
void __register_frame_info_table_bases(void *, void *, void *, void *);
void __register_frame_info_table(void *, void *);
void __register_frame_table(void *);
void *__deregister_frame_info_bases(const void *);
void *__deregister_frame_info(const void *);

static void
frame_sections(const void *begin, int table, void (*apply)(uintptr_t))
{
	const void *const *entry;

	if (!table) {
		apply((uintptr_t)begin);
		return;
	}
	for (entry = begin; *entry != NULL; entry++)
		apply((uintptr_t)*entry);
}

static void
frame_register(const void *begin, struct frame_object *object, int table)
{

	object->begin = begin;
	object->table = table;
	while (atomic_flag_test_and_set_explicit(&frame_lock,
	    memory_order_acquire))
		continue;
	object->next = frame_objects;
	frame_objects = object;
	atomic_flag_clear_explicit(&frame_lock, memory_order_release);
	frame_sections(begin, table, __unw_add_dynamic_eh_frame_section);
}

/* An empty section starts with its zero terminator. */
static int
frame_empty(const void *begin)
{

	return begin == NULL || *(const uint32_t *)begin == 0;
}

void
__register_frame_info_bases(const void *begin, void *object, void *tbase,
    void *dbase)
{

	(void)tbase;
	(void)dbase;
	if (!frame_empty(begin))
		frame_register(begin, object, 0);
}

void
__register_frame_info(const void *begin, void *object)
{

	__register_frame_info_bases(begin, object, NULL, NULL);
}

void
__register_frame_info_table_bases(void *begin, void *object, void *tbase,
    void *dbase)
{

	(void)tbase;
	(void)dbase;
	frame_register(begin, object, 1);
}

void
__register_frame_info_table(void *begin, void *object)
{

	__register_frame_info_table_bases(begin, object, NULL, NULL);
}

void
__register_frame_table(void *begin)
{
	struct frame_object *object;

	object = malloc(sizeof(*object));
	if (object == NULL)
		abort();
	frame_register(begin, object, 1);
}

void *
__deregister_frame_info_bases(const void *begin)
{
	struct frame_object **link, *object;

	while (atomic_flag_test_and_set_explicit(&frame_lock,
	    memory_order_acquire))
		continue;
	for (link = &frame_objects; (object = *link) != NULL;
	    link = &object->next) {
		if (object->begin == begin) {
			*link = object->next;
			break;
		}
	}
	atomic_flag_clear_explicit(&frame_lock, memory_order_release);
	if (object != NULL)
		frame_sections(begin, object->table,
		    __unw_remove_dynamic_eh_frame_section);
	return object;
}

void *
__deregister_frame_info(const void *begin)
{

	return __deregister_frame_info_bases(begin);
}
