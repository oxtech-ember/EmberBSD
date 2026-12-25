/* SPDX-License-Identifier: BSD-2-Clause */
/* Check a kernel file before a loader or a slot can use it. */
#include <sys/param.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "install.h"

/* Compare class, byte order and machine with the running base userland. */
static bool
native_elf(const unsigned char *kernel)
{
	unsigned char header[20];
	int fd = open("/bin/sh", O_RDONLY);
	if (fd == -1 || read(fd, header, sizeof(header)) != sizeof(header) || close(fd))
		errx(1, "cannot identify the running ELF ABI");
	return !memcmp(header, "\177ELF", 4) && !memcmp(kernel, header, 6) &&
	    !memcmp(kernel + 18, header + 18, 2);
}

/* The reason to reject a mapped kernel, or NULL. */
static const char *
rejected(const unsigned char *map, size_t len, const char *commit,
    const char *tag, int raw)
{
	char id[52] = {0};
	int size;

	if ((raw == 1 && memcmp(map + 56, "ARMd", 4)) ||
	    (raw == 2 && memcmp(map, "\x27\x05\x19\x56", 4)) ||
	    (raw != 0 && raw != 1 && raw != 2) ||
	    (!raw && !native_elf(map)))
		return "unexpected kernel format";
	if (commit == NULL)
		return NULL;
	size = snprintf(id, sizeof(id), "EmberBSD:%s", commit);
	if (memmem(map, len, tag, strlen(tag)) == NULL ||
	    (memmem(map, len, id, size + 1) == NULL &&
		(id[size] = '\n', memmem(map, len, id, size + 2) == NULL)))
		return "unexpected kernel or OS build";
	return NULL;
}

/*
 * The source revision that the build recorded in a kernel, as kern.buildinfo
 * says it.  Leave REV empty if the file records none.
 */
void
install_kernel_revision(const char *dir, const char *name, char rev[REVISION_LEN])
{
	static const char prefix[] = "EmberBSD:", dirty[] = "-modified";
	char path[MAXPATHLEN];
	const unsigned char *map, *p, *end;
	struct stat st;
	int fd;

	rev[0] = '\0';
	slot_path(path, sizeof(path), dir, name);
	if ((fd = open(path, O_RDONLY | O_NOFOLLOW)) < 0 || fstat(fd, &st))
		err(1, "%s", path);
	if (!S_ISREG(st.st_mode) || st.st_size == 0 ||
	    (uintmax_t)st.st_size > SIZE_MAX)
		errx(1, "unexpected kernel format: %s", path);
	map = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (map == MAP_FAILED)
		err(1, "%s", path);
	(void)close(fd);
	end = map + st.st_size;
	for (p = map; (p = memmem(p, end - p, prefix, strlen(prefix))) != NULL;) {
		size_t n = 0, left;

		p += strlen(prefix);
		left = end - p;
		while (n < 40 && n < left && p[n] != '\0' &&
		    strchr("0123456789abcdef", p[n]) != NULL)
			n++;
		if (n != 40)
			continue;
		if (left - n >= strlen(dirty) &&
		    !memcmp(p + n, dirty, strlen(dirty)))
			n += strlen(dirty);
		if (n < left && (p[n] == '\0' || p[n] == '\n')) {
			memcpy(rev, p, n);
			rev[n] = '\0';
			break;
		}
	}
	(void)munmap(__UNCONST(map), st.st_size);
}

/*
 * Check both kernel file formats and the build ID carried by the booted kernel.
 * The caller can have a slot mounted and unmounts it at exit.  An open or
 * mapped file keeps that file system busy, so release both before an error.
 */
void
install_check_kernel(const char *dir, const char *name, const char *commit,
    const char *tag, int raw)
{
	char path[MAXPATHLEN];
	const char *reason = "unexpected kernel format";
	struct stat st;
	unsigned char *map = MAP_FAILED;
	int error, fd;

	slot_path(path, sizeof(path), dir, name);
	if ((fd = open(path, O_RDONLY | O_NOFOLLOW)) < 0 || fstat(fd, &st))
		err(1, "%s", path);
	errno = 0;
	if (S_ISREG(st.st_mode) && st.st_size >= 64 &&
	    (uintmax_t)st.st_size <= SIZE_MAX)
		map = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	error = errno;
	(void)close(fd);
	if (map != MAP_FAILED) {
		reason = rejected(map, st.st_size, commit, tag, raw);
		(void)munmap(map, st.st_size);
	} else if (error != 0) {
		errno = error;
		err(1, "%s", path);
	}
	if (reason != NULL)
		errx(1, "%s: %s", reason, path);
}
