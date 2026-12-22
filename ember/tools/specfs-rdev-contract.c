/*	SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * vdevgone(9) finds the open nodes of a detached device by the number
 * that makedev() gives.  A file system can give a node the same major and
 * minor with a sign-extended upper half.  Run spec_node_init() of specfs
 * with such a number and check that the node is the same device.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#undef major
#undef minor
#undef makedev
#define dev_t		kernel_dev_t
typedef uint64_t	dev_t;
typedef int32_t		devmajor_t, devminor_t;
typedef unsigned int	u_int;

#include "dev.inc"

#define NODEV		((dev_t)(-1))

enum vtype { VBLK = 3, VCHR = 4 };

typedef struct vnode vnode_t;
typedef struct specdev {
	void		*sd_mountpoint;
	void		*sd_lockf;
	vnode_t		*sd_bdevvp;
	u_int		sd_opencnt;
	u_int		sd_refcnt;
	u_int		sd_iocnt;
	bool		sd_opened;
	bool		sd_closing;
} specdev_t;
typedef struct specnode {
	vnode_t		*sn_next;
	specdev_t	*sn_dev;
	dev_t		sn_rdev;
	u_int		sn_opencnt;
	bool		sn_gone;
} specnode_t;
struct vnode {
	enum vtype	v_type;
	specnode_t	*v_specnode;
};
#define v_specnext	v_specnode->sn_next
#define v_rdev		v_specnode->sn_rdev

#define KASSERT(e)	assert(e)
#define KM_SLEEP	0
#define kmem_alloc(n, f)	malloc(n)
#define kmem_free(p, n)	free(p)
#define mutex_enter(m)	((void)0)
#define mutex_exit(m)	((void)0)

#include "hash.inc"

static vnode_t *specfs_hash[SPECHSZ];

#include "init.inc"

/* The match of spec_node_lookup_by_dev(). */
static int
nodes_of(enum vtype type, dev_t dev)
{
	const vnode_t *vp;
	int n = 0;

	for (vp = specfs_hash[SPECHASH(dev)]; vp; vp = vp->v_specnext)
		if (type == vp->v_type && dev == vp->v_rdev)
			n++;
	return n;
}

#define CHECK(e)	do {						\
	if (!(e)) {							\
		fprintf(stderr, "failed: %s\n", #e);			\
		return 1;						\
	}								\
} while (0)

int
main(void)
{
	/* /dev/dtyU0: major 66, minor 0x80000, as a 32-bit signed number. */
	const dev_t dialout = makedev(66, 0x80000);
	const dev_t extended = (dev_t)(int32_t)0x80004200u;
	vnode_t image = { .v_type = VCHR };
	vnode_t mknod = { .v_type = VCHR };
	vnode_t plain = { .v_type = VCHR };
	vnode_t none = { .v_type = VCHR };

	CHECK(dialout == 0x80004200u);
	CHECK(extended != dialout);

	spec_node_init(&image, extended);
	CHECK(image.v_rdev == dialout);
	CHECK(nodes_of(VCHR, dialout) == 1);

	/* A second node of the device shares its open and close state. */
	spec_node_init(&mknod, dialout);
	CHECK(nodes_of(VCHR, dialout) == 2);
	CHECK(mknod.v_specnode->sn_dev == image.v_specnode->sn_dev);
	CHECK(mknod.v_specnode->sn_dev->sd_refcnt == 2);

	spec_node_init(&plain, makedev(66, 1));
	CHECK(plain.v_rdev == 0x4201);
	CHECK(plain.v_specnode->sn_dev != image.v_specnode->sn_dev);

	spec_node_init(&none, NODEV);
	CHECK(none.v_rdev == NODEV);

	puts("specfs node numbers: passed");
	return 0;
}
