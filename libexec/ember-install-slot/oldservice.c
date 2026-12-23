/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The update service of a client from before hold.json writes every slot of the
 * installation.  After a rollback that slot holds the system that the user left,
 * with its changes.  These functions find such a client and turn its service
 * off in the older root.
 */
#include <sys/mman.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "install.h"

static void
root_path(char *path, size_t size, const char *root, const char *rel)
{
	if ((size_t)snprintf(path, size, "%s/%s", root, rel) >= size)
		errx(1, "path is too long: %s", rel);
}

/* Return true if the client of the root reads hold.json, or has no client. */
bool
install_client_holds(const char *root)
{
	static const char record[] = "/var/db/ember-update/hold.json";
	char path[MAXPATHLEN];
	struct stat st;
	void *map;
	bool found = false;
	int fd;

	root_path(path, sizeof(path), root, "usr/sbin/ember-update");
	if ((fd = open(path, O_RDONLY | O_NOFOLLOW)) < 0) {
		if (errno == ENOENT)
			return true;	/* no client, no service */
		err(1, "%s", path);
	}
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
	    (map = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0)) !=
	    MAP_FAILED) {
		found = memmem(map, st.st_size, record, sizeof(record)) != NULL;
		(void)munmap(map, st.st_size);
	}
	(void)close(fd);
	return found;
}

/*
 * Add the setting to etc/rc.conf.d/ember_update of the root.  The directory
 * must exist.  The setting only turns the service off: it never turns on a
 * service that the site keeps off.  The boot script still checks the trial.
 */
void
install_stop_old_service(const char *root)
{
	/*
	 * A later update copies this file to the slot that it prepares, so
	 * the setting tests the client of the system that reads it.
	 */
	static const char off[] = "# ember-update rollback: the service of an "
	    "older client overwrites the\n# newer slot.\n"
	    "/usr/bin/grep -qF /var/db/ember-update/hold.json "
	    "/usr/sbin/ember-update ||\n\tember_update=NO\n";
	char path[MAXPATHLEN], old[8192];
	ssize_t n;
	int fd;

	root_path(path, sizeof(path), root, "etc/rc.conf.d/ember_update");
	if ((fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_NOFOLLOW,
	    0644)) < 0 || (n = read(fd, old, sizeof(old) - 1)) < 0) {
		if (fd >= 0)
			(void)close(fd);
		err(1, "%s", path);
	}
	old[n] = '\0';
	if (strstr(old, off) == NULL &&
	    (dprintf(fd, "%s%s", n && old[n - 1] != '\n' ? "\n" : "",
	    off) < 0 || fsync(fd))) {
		(void)close(fd);
		err(1, "%s", path);
	}
	if (close(fd))
		err(1, "%s", path);
}
