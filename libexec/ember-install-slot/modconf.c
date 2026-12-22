/* SPDX-License-Identifier: BSD-2-Clause */
/* Keep /etc/modules.conf valid when a profile switch renames a module. */
#include <sys/param.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "install.h"

/* Replace the module name and keep the rest of each line. */
void
install_rename_module(const char *root, const char *from, const char *to)
{
	char path[MAXPATHLEN], tmp[MAXPATHLEN], *line = NULL;
	struct stat st;
	FILE *in, *out;
	size_t cap = 0, lead, name;
	ssize_t len;
	int fd;

	check_parents(root, "etc/modules.conf");
	if ((size_t)snprintf(path, sizeof(path), "%s/etc/modules.conf", root) >=
	    sizeof(path) ||
	    (size_t)snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path) >= sizeof(tmp))
		errx(1, "module configuration path too long");
	if (lstat(path, &st)) {
		if (errno == ENOENT)
			return;
		err(1, "%s", path);
	}
	if (!S_ISREG(st.st_mode))
		errx(1, "module configuration is not a regular file: %s", path);
	if ((in = fopen(path, "r")) == NULL)
		err(1, "%s", path);
	if ((fd = mkstemp(tmp)) < 0 || (out = fdopen(fd, "w")) == NULL)
		err(1, "%s", tmp);
	while ((len = getline(&line, &cap, in)) >= 0) {
		lead = strspn(line, " \t");
		name = strcspn(line + lead, " \t\r\n#");
		if (name == strlen(from) && memcmp(line + lead, from, name) == 0) {
			(void)fwrite(line, 1, lead, out);
			(void)fputs(to, out);
			lead += name;
			(void)fwrite(line + lead, 1, (size_t)len - lead, out);
		} else
			(void)fwrite(line, 1, (size_t)len, out);
	}
	if (ferror(in) || fclose(in))
		err(1, "%s", path);
	free(line);
	if (fchown(fd, st.st_uid, st.st_gid) || fchmod(fd, st.st_mode & ALLPERMS) ||
	    fflush(out) || ferror(out) || fsync(fd) || fclose(out) ||
	    rename(tmp, path))
		err(1, "%s", tmp);
}
