/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise short reads without a device, a chroot or a signed release. */
#ifdef __linux__
#define _GNU_SOURCE
#endif
#include <err.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "local.h"

#ifdef __linux__
static ssize_t
short_read(void *cookie, char *buf, size_t size)
#else
static int
short_read(void *cookie, char *buf, int size)
#endif
{
	int *calls = cookie;

	if (size <= 0)
		errx(1, "expected a read request");
	switch (++*calls) {
	case 1:
		*buf = 'x';
		return 1;
	case 2:
		errno = EIO;
		return -1;
	default:
		return 0;
	}
}

int
main(void)
{
	int calls = 0;
#ifdef __linux__
	cookie_io_functions_t ops = { .read = short_read };
	FILE *in = fopencookie(&calls, "r", ops);
#else
	FILE *in = funopen(&calls, short_read, NULL, NULL, NULL);
#endif
	FILE *out = tmpfile();
	char data[65537], copy[sizeof(data)];

	if (!in || !out)
		err(1, "open error fixture");
	if (eu_copy_stream(in, out) != -1 || !ferror(in) || calls != 2)
		errx(1, "expected the copy to stop at the first input error");
	if (fclose(in) || fclose(out))
		err(1, "close error fixture");
	memset(data, 'a', sizeof(data));
	data[sizeof(data) - 1] = 'z';
	in = tmpfile();
	out = tmpfile();
	if (!in || !out || fwrite(data, 1, sizeof(data), in) != sizeof(data) ||
	    fseek(in, 0, SEEK_SET))
		err(1, "prepare receipt");
	if (eu_copy_stream(in, out) || !feof(in))
		errx(1, "expected a complete receipt");
	if (fseek(out, 0, SEEK_SET) ||
	    fread(copy, 1, sizeof(copy), out) != sizeof(copy))
		err(1, "read receipt");
	if (memcmp(data, copy, sizeof(data)) || fgetc(out) != EOF || ferror(out))
		errx(1, "receipt differs");
	if (fclose(in) || fclose(out))
		err(1, "close receipt");
	return 0;
}
