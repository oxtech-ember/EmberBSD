/* SPDX-License-Identifier: BSD-2-Clause */
/* Read the boot receipt while another process uses /dev/efi. */
#include <sys/types.h>
#include <sys/efiio.h>
#include <sys/ioctl.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int busy, opens, fault;

static int
test_open(const char *path, int flags)
{
	(void)path;
	(void)flags;
	opens++;
	if (fault != 0) {
		errno = fault;
		return -1;
	}
	if (busy > 0) {
		busy--;
		errno = EBUSY;
		return -1;
	}
	return 100;
}

static int
test_ioctl(int fd, unsigned long cmd, struct efi_var_ioc *v)
{
	assert(fd == 100 && cmd == EFIIOC_VAR_GET);
	v->attrib = EFI_VARIABLE_BOOTSERVICE_ACCESS |
	    EFI_VARIABLE_RUNTIME_ACCESS;
	memcpy(v->data, "BT", 2);
	v->datasize = 2;
	return 0;
}

static int
test_close(int fd)
{
	return fd == 100 ? 0 : -1;
}

static int
test_nanosleep(const struct timespec *t, struct timespec *left)
{
	(void)t;
	(void)left;
	return 0;
}

#define open(path, flags)	test_open(path, flags)
#define ioctl(fd, cmd, v)	test_ioctl(fd, cmd, v)
#define close(fd)		test_close(fd)
#define nanosleep(t, left)	test_nanosleep(t, left)
#include "../efi.c"

int
main(void)
{
	/* The device becomes free. */
	busy = 3;
	assert(efi_trial("B") == 1 && opens == 4);

	/* The device stays busy. */
	busy = 1000;
	opens = 0;
	assert(efi_trial("B") == -1 && errno == EBUSY && opens == 200);

	/* Another error is final. */
	fault = ENXIO;
	opens = 0;
	assert(efi_trial("B") == -1 && errno == ENXIO && opens == 1);
	puts("boot receipt ok");
	return 0;
}
