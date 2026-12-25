/*
 * Origin: EmberBSD - durability of synchronous writes on a logging FFS,
 * AI-assisted.
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * A new file must survive a crash after fsync(2), fdatasync(2) or a
 * synchronous write returned success.  The file system is mounted with
 * "log".  A copy of its image, made while it is mounted, holds what the
 * kernel had written to the disk.  The copy is mounted, the log is
 * replayed, and the file is compared.  The volatile cache of a drive is
 * not modelled.
 */

#include <sys/types.h>
#include <sys/mount.h>
#include <sys/stat.h>

#include <atf-c.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ufs/ufs/ufsmount.h>

#include <rump/rump.h>
#include <rump/rump_syscalls.h>

#include "h_macros.h"

#define IMAGE	"ffs.img"
#define CRASH	"crash.img"
#define CHUNK	4096
/*
 * A small file has direct blocks only, so no dirty buffer forces a commit.
 * A larger one crosses the 64 KiB boundary where WRITE starts a write-behind.
 */
#define SMALL	12345
#define LARGE	65536

enum how { BY_FSYNC, BY_FDATASYNC, BY_RANGE, BY_OSYNC, BY_ODSYNC };

static void
mount_image(const char *image, const char *dev, const char *dir)
{
	struct ufs_args args;

	RL(rump_pub_etfs_register(dev, image, RUMP_ETFS_BLK));
	RL(rump_sys_mkdir(dir, 0777));
	memset(&args, 0, sizeof(args));
	args.fspec = __UNCONST(dev);
	RL(rump_sys_mount(MOUNT_FFS, dir, MNT_LOG, &args, sizeof(args)));
}

static void
survives(enum how how)
{
	static char data[LARGE], back[LARGE];
	struct stat st;
	int fd, flags, off, len, size;

	RZ(system("newfs -O 2 -F -s 16m " IMAGE " >/dev/null"));
	RZ(rump_init());
	mount_image(IMAGE, "/dev/live", "/live");

	size = (how == BY_OSYNC || how == BY_ODSYNC) ? LARGE : SMALL;
	arc4random_buf(data, sizeof(data));
	flags = O_CREAT | O_WRONLY;
	if (how == BY_OSYNC)
		flags |= O_SYNC;
	if (how == BY_ODSYNC)
		flags |= O_DSYNC;

	/* The directory and the file exist in the log only. */
	RL(rump_sys_mkdir("/live/dir", 0777));
	RL(fd = rump_sys_open("/live/dir/file", flags, 0644));
	for (off = 0; off < size; off += len) {
		len = size - off < CHUNK ? size - off : CHUNK;
		ATF_REQUIRE_EQ(rump_sys_write(fd, data + off, len), len);
	}
	switch (how) {
	case BY_FSYNC:
		RL(rump_sys_fsync(fd));
		break;
	case BY_FDATASYNC:
		RL(rump_sys_fdatasync(fd));
		break;
	case BY_RANGE:
		RL(rump_sys_fsync_range(fd, FDATASYNC, 0, size));
		break;
	case BY_OSYNC:
	case BY_ODSYNC:
		break;
	}

	/* The crash: what is on the disk now. */
	RZ(system("cp " IMAGE " " CRASH));

	mount_image(CRASH, "/dev/crash", "/crash");
	ATF_REQUIRE_MSG(rump_sys_stat("/crash/dir/file", &st) == 0,
	    "the file is lost");
	ATF_REQUIRE_EQ_MSG(st.st_size, (off_t)size,
	    "size %jd", (intmax_t)st.st_size);
	RL(fd = rump_sys_open("/crash/dir/file", O_RDONLY));
	ATF_REQUIRE_EQ(rump_sys_read(fd, back, size), (ssize_t)size);
	ATF_REQUIRE_MSG(memcmp(data, back, size) == 0,
	    "the content differs");
}

#define SYNC_TEST(name, how, what)					\
	ATF_TC(name);							\
	ATF_TC_HEAD(name, tc)						\
	{								\
		atf_tc_set_md_var(tc, "descr",				\
		    "a new file survives a crash after " what);		\
	}								\
	ATF_TC_BODY(name, tc)						\
	{								\
		survives(how);						\
	}

SYNC_TEST(fsync, BY_FSYNC, "fsync(2)")
SYNC_TEST(fdatasync, BY_FDATASYNC, "fdatasync(2)")
SYNC_TEST(fsync_range, BY_RANGE, "fsync_range(2) with FDATASYNC")
SYNC_TEST(o_sync, BY_OSYNC, "a write with O_SYNC")
SYNC_TEST(o_dsync, BY_ODSYNC, "a write with O_DSYNC")

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, fsync);
	ATF_TP_ADD_TC(tp, fdatasync);
	ATF_TP_ADD_TC(tp, fsync_range);
	ATF_TP_ADD_TC(tp, o_sync);
	ATF_TP_ADD_TC(tp, o_dsync);

	return atf_no_error();
}
