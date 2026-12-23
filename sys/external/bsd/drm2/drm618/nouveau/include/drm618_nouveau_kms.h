/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 EmberBSD contributors.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * What the nouveau display sources take from Linux headers that the layer
 * does not have.  Forced into every file of nouveau618 by its Makefile.
 */

#ifndef _DRM618_NOUVEAU_KMS_H_
#define _DRM618_NOUVEAU_KMS_H_

#include <sys/types.h>
#include <sys/stddef.h>

#include <linux/notifier.h>

struct device;
struct fb_var_screeninfo;
struct fb_cmap;

/* linux/overflow.h: an on-stack object with a flexible array member. */
#define	DEFINE_RAW_FLEX(type, name, member, count)			\
	union {								\
		unsigned char bytes[offsetof(type, member) +		\
		    (count) * sizeof(((type *)0)->member[0])];		\
		type obj;						\
	} name##_u = { .bytes = { 0 } };				\
	type *name = &name##_u.obj
#define	__member_size(p)	__builtin_object_size((p), 0)

/*
 * linux/component.h: there is no HDA component binding.  The driver writes
 * the ELD to the codec through GSP-RM.  component_add() must succeed because
 * the audio mutex is initialised only after it.
 */
struct component_ops {
	int (*bind)(struct device *, struct device *, void *);
	void (*unbind)(struct device *, struct device *, void *);
};
#define	component_add(dev, ops)		((void)(dev), (void)(ops), 0)
#define	component_del(dev, ops)		((void)(dev), (void)(ops))
#define	DL_FLAG_STATELESS		1
#define	device_link_add(c, s, f)	((void *)(s))

/* ACPI video brightness events belong to the panel, which i915 or efifb own. */
#define	ACPI_VIDEO_CLASS		"video"
#define	ACPI_VIDEO_NOTIFY_PROBE		0x81
#ifndef NOTIFY_BAD
#define	NOTIFY_BAD			0x8002
#endif
struct acpi_bus_event {
	char device_class[20];
	unsigned int type;
};
#define	register_acpi_notifier(nb)	((void)(nb), 0)
#define	unregister_acpi_notifier(nb)	((void)(nb), 0)

#endif	/* _DRM618_NOUVEAU_KMS_H_ */
