/* SPDX-License-Identifier: BSD-2-Clause */
/* Pure checks for the move from a single EFI root to A/B slots. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "adopt_check.h"

#define ALNUM "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"

int
adopt_label_ok(const char *s)
{
	size_t n = s ? strlen(s) : 0;

	return n >= 1 && n <= 36 && strchr(ALNUM, s[0]) != NULL &&
	    strspn(s, ALNUM "._-") == n;
}

int
adopt_provider_ok(const char *s)
{
	size_t n = s ? strlen(s) : 0;

	return n >= 1 && n <= 31 && strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789-") == n &&
	    s[0] != '-';
}

int
adopt_arg_ok(const char *arch, const char *arg)
{
	size_t n;

	if (arg == NULL)
		return 0;
	if (strcmp(arg, "-v") == 0)
		return 1;
	if (arch == NULL || strcmp(arch, "aarch64") != 0 ||
	    strncmp(arg, "console=", 8) != 0)
		return 0;
	n = strlen(arg + 8);
	return n > 0 && strspn(arg + 8, ALNUM ",._-") == n;
}

int
adopt_path_ok(const char *p)
{
	size_t n;

	if (p == NULL || *p == '\0' || *p == '/')
		return 0;
	for (;;) {
		n = strcspn(p, "/");
		if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
			return 0;
		if (strspn(p, ALNUM "-_.+*?[]") < n)
			return 0;
		p += n;
		if (*p == '\0')
			return 1;
		p++;
	}
}

static int
below(const char *path, const char *dir)
{
	size_t n = strlen(dir);

	return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

int
adopt_path_reserved(const char *p)
{
	static const char *const names[] = {
		"etc/fstab", "etc/ember-update-profile.json", "etc/ember-os-health",
		"etc/mtree", "var/db/ember-update", "var/run", "var/tmp", "tmp", "dev",
		"proc", "kern", "boot", "netbsd", "usr/libexec", "usr/sbin", "bin",
		"sbin", "lib", "libexec", "etc/openssl/emberbsd-release-root.pem",
	};

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (below(p, names[i]))
			return 1;
	return 0;
}

const char *
adopt_loader_name(const char *arch)
{
	if (arch != NULL && strcmp(arch, "aarch64") == 0)
		return "bootaa64.efi";
	if (arch != NULL && strcmp(arch, "x86_64") == 0)
		return "bootx64.efi";
	return NULL;
}

static unsigned
get16(const unsigned char *p)
{
	return p[0] | (unsigned)p[1] << 8;
}

int
adopt_efi_ok(const unsigned char *d, size_t n, const char *arch)
{
	unsigned machine;
	size_t pe;

	if (arch == NULL)
		return 0;
	machine = strcmp(arch, "aarch64") == 0 ? 0xaa64 :
	    strcmp(arch, "x86_64") == 0 ? 0x8664 : 0;
	if (machine == 0 || n < 64 || d[0] != 'M' || d[1] != 'Z')
		return 0;
	pe = (size_t)d[0x3c] | (size_t)d[0x3d] << 8 | (size_t)d[0x3e] << 16 |
	    (size_t)d[0x3f] << 24;
	if (pe < 64 || pe > n || n - pe < 94 || memcmp(d + pe, "PE\0\0", 4) != 0 ||
	    get16(d + pe + 4) != machine || get16(d + pe + 20) < 70 ||
	    get16(d + pe + 24) != 0x20b || get16(d + pe + 92) != 10)
		return 0;
	/* A qualification loader would start any slot without a reset guard. */
	return memmem(d, n, "EFIBOOT_SLOT_TEST_ONLY", 22) == NULL;
}

int
adopt_menu(char *buf, size_t cap, char slot, int partition, const char *root,
    const char *arch, const char *const *args, size_t nargs)
{
	char command[512];
	int len;

	if ((slot != 'A' && slot != 'B') || partition < 1 || partition > 16)
		return -1;
	len = snprintf(command, sizeof(command), "boot bootpart%c:netbsd",
	    'a' + partition - 1);
	for (size_t i = 0; len > 0 && i < nargs; i++)
		len += snprintf(command + len, len < (int)sizeof(command) ?
		    sizeof(command) - len : 0, " %s", args[i]);
	if (len > 0 && arch != NULL && strcmp(arch, "aarch64") == 0)
		len += snprintf(command + len, len < (int)sizeof(command) ?
		    sizeof(command) - len : 0, " root=NAME=%s", root);
	if (len < 0 || len >= (int)sizeof(command))
		return -1;
	len = snprintf(buf, cap, "menu=Boot EmberBSD slot %c:%s\ndefault=1\ntimeout=0\n",
	    slot, command);
	return len < 0 || (size_t)len >= cap ? -1 : len;
}
