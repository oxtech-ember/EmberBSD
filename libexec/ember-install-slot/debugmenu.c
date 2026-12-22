/* SPDX-License-Identifier: BSD-2-Clause */
/* Offer the debug kernel of an EFI slot in the menu of that slot. */
#include <sys/param.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "install.h"

#define MENU_MAX	4096
#define TARGET		"boot bootpart"

static int
append(char *out, size_t cap, size_t *len, const char *s, size_t n)
{
	if (n >= cap - *len)
		return -1;
	memcpy(out + *len, s, n);
	*len += n;
	out[*len] = '\0';
	return 0;
}

static int
append_text(char *out, size_t cap, size_t *len, const char *s)
{
	return append(out, cap, len, s, strlen(s));
}

/*
 * Rewrite the menu of a slot.  With a debug kernel, the second entry boots
 * netbsd.debug/kernel with the commands of the first entry, and the menu waits
 * for three seconds.  Without it, remove that entry and the wait.  Return 1
 * if the text changed, 0 if not, and -1 if the first entry cannot be copied.
 */
int
install_debug_menu(const char *old, char *out, size_t cap, char slot, int debug)
{
	char main_title[64], debug_title[64];
	const char *line, *end;
	size_t len = 0, mlen, dlen;
	int had = 0, added = 0;

	(void)snprintf(main_title, sizeof(main_title),
	    "menu=Boot EmberBSD slot %c:", slot);
	(void)snprintf(debug_title, sizeof(debug_title),
	    "menu=Boot EmberBSD slot %c debug:", slot);
	mlen = strlen(main_title);
	dlen = strlen(debug_title);
	if (cap == 0)
		return -1;
	out[0] = '\0';
	for (line = old; *line; line = end) {
		end = line + strcspn(line, "\n");
		if (*end)
			end++;
		if (strncmp(line, debug_title, dlen) == 0)
			had = 1;
	}
	for (line = old; *line; line = end) {
		size_t n = strcspn(line, "\n");

		end = line + n + (line[n] == '\n');
		if (strncmp(line, debug_title, dlen) == 0)
			continue;
		if (strncmp(line, "timeout=", 8) == 0) {
			const char *value = line + 8;
			size_t vlen = n - 8;

			if (debug && vlen == 1 && *value == '0')
				value = "3";
			else if (!debug && had && vlen == 1 && *value == '3')
				value = "0";
			if (append_text(out, cap, &len, "timeout=") ||
			    append(out, cap, &len, value, vlen) ||
			    append_text(out, cap, &len, "\n"))
				return -1;
			continue;
		}
		if (append(out, cap, &len, line, (size_t)(end - line)))
			return -1;
		if (!debug || added || strncmp(line, main_title, mlen) != 0)
			continue;

		const char *command = line + mlen, *stop = line + n;
		const char *boot = strstr(command, TARGET);
		const char *kernel;

		if (boot == NULL || boot >= stop)
			return -1;
		/* "boot bootpartX:netbsd", then the flags. */
		kernel = boot + strlen(TARGET);
		if (kernel + 8 > stop || kernel[1] != ':' ||
		    strncmp(kernel + 2, "netbsd", 6) != 0 ||
		    (kernel + 8 < stop && kernel[8] != ' ' && kernel[8] != ';'))
			return -1;
		if (line[n] != '\n' && append_text(out, cap, &len, "\n"))
			return -1;
		if (append_text(out, cap, &len, debug_title) ||
		    append(out, cap, &len, command,
		    (size_t)(kernel + 8 - command)) ||
		    append_text(out, cap, &len, ".debug/kernel") ||
		    append(out, cap, &len, kernel + 8,
		    (size_t)(stop - (kernel + 8))) ||
		    append_text(out, cap, &len, "\n"))
			return -1;
		added = 1;
	}
	if (debug && !added)
		return -1;
	return strcmp(old, out) != 0;
}

/* Make the menu of the prepared slot match the kernels of its root. */
void
install_sync_debug_menu(const char *markers, int dest, int debug)
{
	char path[MAXPATHLEN], tmp[MAXPATHLEN], old[MENU_MAX], new[MENU_MAX];
	const char slot = dest ? 'B' : 'A';
	ssize_t n;
	int fd, rv;

	if ((size_t)snprintf(path, sizeof(path), "%s/boot-%c.cfg", markers,
	    dest ? 'b' : 'a') >= sizeof(path) ||
	    (size_t)snprintf(tmp, sizeof(tmp), "%s/boot-%c.new", markers,
	    dest ? 'b' : 'a') >= sizeof(tmp))
		errx(1, "boot menu path too long");
	fd = open(path, O_RDONLY | O_NOFOLLOW);
	if (fd < 0) {
		if (errno == ENOENT && !debug)
			return;
		err(1, "%s", path);
	}
	if ((n = read(fd, old, sizeof(old))) < 0 || close(fd))
		err(1, "%s", path);
	if (n == (ssize_t)sizeof(old) || memchr(old, '\0', (size_t)n) != NULL)
		errx(1, "invalid boot menu: %s", path);
	old[n] = '\0';
	rv = install_debug_menu(old, new, sizeof(new), slot, debug);
	if (rv < 0) {
		/* A site menu stays as it is.  The update does not fail. */
		warnx("%s: no entry to copy for the debug kernel", path);
		return;
	}
	if (rv == 0)
		return;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
	if (fd < 0 || write(fd, new, strlen(new)) != (ssize_t)strlen(new) ||
	    fsync(fd) || close(fd) || rename(tmp, path))
		err(1, "%s", tmp);
	if ((fd = open(markers, O_RDONLY | O_DIRECTORY)) < 0 || fsync(fd) ||
	    close(fd))
		err(1, "%s", markers);
}
