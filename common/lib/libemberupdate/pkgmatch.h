/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef EMBER_UPDATE_PKGMATCH_H
#define EMBER_UPDATE_PKGMATCH_H

#include <sys/wait.h>
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

/* Use the native pkg_install rules for Dewey versions and match expressions. */
static inline int
eu_pkg_match(const char *pattern, const char *name)
{
	pid_t child = fork();
	int st;
	if (child < 0)
		return -1;
	if (child == 0) {
		execl("/usr/sbin/pkg_admin", "pkg_admin", "pmatch", pattern, name,
		      (char *)NULL);
		_exit(127);
	}
	while (waitpid(child, &st, 0) < 0)
		if (errno != EINTR)
			return -1;
	if (!WIFEXITED(st) || WEXITSTATUS(st) > 1)
		return -1;
	return WEXITSTATUS(st) == 0;
}

static inline bool
eu_pkgname(const char *s)
{
	const char *v;
	return s && strlen(s) <= 240 && isalnum((unsigned char)s[0]) &&
	       s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456"
			   "789_+.-")] == 0 &&
	       (v = strrchr(s, '-')) && v != s && v[1] >= '0' && v[1] <= '9';
}

#endif
