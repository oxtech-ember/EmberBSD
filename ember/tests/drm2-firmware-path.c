/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: sys/external/bsd/drm2/drm618/include/drm618_fwpath.h; the GPL original was not read.
 *
 * Host checks of drm618_firmware_relpath: the rule that turns the name of a firmware image into the path below
 * the firmware directories.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "drm618_fwpath.h"

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

static void
ok(const char *drv, const char *image, const char *want)
{
	char buf[128];

	buf[0] = 'x';
	CHECK(drm618_firmware_relpath(buf, sizeof(buf), drv, image) == 0);
	CHECK(strcmp(buf, want) == 0);
}

static void
bad(const char *drv, const char *image, int err)
{
	char buf[128];

	CHECK(drm618_firmware_relpath(buf, sizeof(buf), drv, image) == err);
}

int
main(void)
{
	char small[16];

	ok("i915drm618", "i915/mtl_dmc.bin", "i915drm618/i915/mtl_dmc.bin");
	ok("i915drm618", "mtl_dmc.bin", "i915drm618/mtl_dmc.bin");
	/* the driver's own name in front is taken off, only as a whole component */
	ok("i915drm618", "i915drm618/i915/mtl_dmc.bin", "i915drm618/i915/mtl_dmc.bin");
	ok("i915drm618", "i915drm618x/foo.bin", "i915drm618/i915drm618x/foo.bin");
	ok("i915drm618", "i915drm618", "i915drm618/i915drm618");
	ok("i915drm618", "a/b/c.bin", "i915drm618/a/b/c.bin");
	ok("pci", ".hidden", "pci/.hidden");
	ok("pci", "a..b/c", "pci/a..b/c");
	/* names that would leave the directory, or are empty or absolute */
	bad("i915drm618", "../etc/passwd", -EINVAL);
	bad("i915drm618", "a/../b", -EINVAL);
	bad("i915drm618", "a/..", -EINVAL);
	bad("i915drm618", "a/./b", -EINVAL);
	bad("i915drm618", "/abs/x.bin", -EINVAL);
	bad("i915drm618", "a//b", -EINVAL);
	bad("i915drm618", "a/", -EINVAL);
	bad("i915drm618", "", -EINVAL);
	bad("i915drm618", NULL, -EINVAL);
	bad("i915drm618/", "x", -EINVAL);
	bad("", "x", -EINVAL);
	bad(NULL, "x", -EINVAL);
	bad("i915drm618", "i915drm618/", -EINVAL);		/* nothing left after the driver's name */
	/* the buffer */
	memset(small, 'x', sizeof(small));
	CHECK(drm618_firmware_relpath(small, sizeof(small), "i915drm618", "i915/mtl_dmc.bin") == -ENAMETOOLONG);
	CHECK(small[0] == '\0');
	CHECK(drm618_firmware_relpath(small, 0, "i915drm618", "x") == -ENAMETOOLONG);
	CHECK(drm618_firmware_relpath(small, 13, "pci", "ab") == 0 && strcmp(small, "pci/ab") == 0);
	CHECK(drm618_firmware_relpath(small, 6, "pci", "ab") == -ENAMETOOLONG);	/* the NUL needs a place too */
	CHECK(drm618_firmware_relpath(small, 7, "pci", "ab") == 0);
#ifdef FWPATH_SELFTEST_FAIL
	CHECK(0);
#endif
	if (t_fail != 0)
		printf("drm2-firmware-path: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-firmware-path: %d checks, 0 failed\n", t_run);
	return t_fail != 0;
}
