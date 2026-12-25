/* SPDX-License-Identifier: BSD-2-Clause */
/* Check a kernel on a mounted file system that the program releases at exit. */
#include <sys/param.h>
#include <sys/mount.h>
#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "install.h"

static const char *mounted;

static void
release(void)
{
	if (unmount(mounted, 0))
		warn("cannot unmount %s", mounted);
}

void
slot_path(char *dst, size_t cap, const char *dir, const char *leaf)
{
	if ((size_t)snprintf(dst, cap, "%s/%s", dir, leaf) >= cap)
		errx(1, "path too long");
}

int
main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "revision")) {
		char revision[REVISION_LEN];
		install_kernel_revision(argv[2], argv[3], revision);
		puts(revision);
		return 0;
	}
	if (argc != 4)
		return 2;
	mounted = argv[1];
	if (atexit(release))
		err(1, "atexit");
	install_check_kernel(mounted, argv[2], argv[3], "(TEST)", 0);
	return 0;
}
