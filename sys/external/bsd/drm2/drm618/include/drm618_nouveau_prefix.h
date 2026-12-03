/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Compatibility definitions for the Nouveau GB20x kernel module.
 * The I/O aliases are for the amd64 MMIO accessors.
 */
#ifndef DRM618_NOUVEAU_PREFIX_H
#define DRM618_NOUVEAU_PREFIX_H

#include <linux/io.h>
#include <linux/refcount.h>
#include <linux/kref.h>
#include <linux/scatterlist.h>
#include <linux/acpi.h>

/* NVIF requires a named header and direct access to the same members. */
#define struct_group_tagged(tag, member, ...) \
	union { \
		struct { __VA_ARGS__ }; \
		struct tag { __VA_ARGS__ } member; \
	}
#undef static_assert
#define static_assert(test, ...) _Static_assert((test), "" __VA_ARGS__)

static inline uint8_t
ioread8(const volatile void *reg)
{
	return readb(reg);
}

static inline void
iowrite8(uint8_t value, volatile void *reg)
{
	writeb(value, reg);
}

static inline void
iowrite16(uint16_t value, volatile void *reg)
{
	writew(value, reg);
}

/* Use the exact wire size, apart from the union's possible alignment padding. */
#define NOUVEAU_FLEX(type, ptr, member, count)					\
	union {									\
		type header;							\
		unsigned char bytes[sizeof(type) +				\
		    (count) * sizeof(((type *)0)->member[0])];			\
	} ptr##_storage = {0};							\
	type *ptr = &ptr##_storage.header

static inline uint32_t
ioread32(const volatile void *reg)
{
	return readl(reg);
}

static inline void
iowrite32(uint32_t value, volatile void *reg)
{
	writel(value, reg);
}

#endif
