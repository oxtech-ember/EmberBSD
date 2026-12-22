/* SPDX-License-Identifier: BSD-2-Clause */
/* Check installed reverse dependencies before changing a package prefix. */

#include <sys/param.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <ctype.h>
#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stringlist.h>
#include <unistd.h>

#include "install.h"
#include "pkgmatch.h"

struct summary {
	StringList *depends, *provides;
};

static bool
matches(const char *pattern, const char *name)
{
	int result;

	/* Skip unrelated literal prefixes without starting pkg_admin. */
	if (strncmp(pattern, name, strcspn(pattern, "<>{[*?\\")) != 0)
		return false;
	result = eu_pkg_match(pattern, name);
	if (result < 0)
		errx(1, "cannot check dependency %s of %s", pattern, name);
	return result != 0;
}

static FILE *
record(const char *db, const char *name, const char *leaf, bool optional)
{
	char dir[MAXPATHLEN], path[MAXPATHLEN];
	FILE *f;

	slot_path(dir, sizeof(dir), db, name);
	slot_path(path, sizeof(path), dir, leaf);
	f = fopen(path, "r");
	if (!f && (!optional || errno != ENOENT))
		err(1, "%s", path);
	return f;
}

static void
finish(FILE *f, char *line)
{
	free(line);
	if (ferror(f) || fclose(f))
		err(1, "read package metadata");
}

static struct pkg_change *
find_base(struct pkg_change *plan, const char *name)
{
	size_t len = strrchr(name, '-') - name;

	for (; plan->name; plan++)
		if ((size_t)(strrchr(plan->name, '-') - plan->name) == len &&
		    !strncmp(plan->name, name, len))
			return plan;
	return NULL;
}

static void
inventory(struct pkg_change *plan, const char *db)
{
	struct dirent *entry;
	DIR *dir = opendir(db);

	if (!dir) {
		if (errno == ENOENT)
			return;
		err(1, "%s", db);
	}
	for (;;) {
		struct pkg_change *p;
		char *line = NULL;
		size_t cap = 0;
		FILE *f;

		errno = 0;
		if ((entry = readdir(dir)) == NULL) {
			if (errno)
				err(1, "%s", db);
			break;
		}
		if (!eu_pkgname(entry->d_name) ||
		    !(p = find_base(plan, entry->d_name)))
			continue;
		f = record(db, entry->d_name, "+CONTENTS", true);
		if (!f)
			continue;
		fclose(f);
		if (p->installed)
			errx(1, "ambiguous installed package: %s", p->name);
		if (!(p->installed = strdup(entry->d_name)))
			err(1, "strdup");
		p->automatic = false;
		if (p->manual ||
		    !(f = record(db, p->installed, "+INSTALLED_INFO", true)))
			continue;
		while (getline(&line, &cap, f) >= 0) {
			line[strcspn(line, "\r\n")] = 0;
			if (!strcasecmp(line, "automatic=YES"))
				p->automatic = true;
		}
		finish(f, line);
	}
	closedir(dir);
}

/* Read the signed archive itself. The plan specifies its identity and order. */
static void
inspect(struct summary *s, const char *root, const char *inside, const char *name)
{
	char path[MAXPATHLEN], conf[MAXPATHLEN], leaf[NAME_MAX + 1], *line = NULL;
	int fd[2], status;
	pid_t pid;
	size_t cap = 0;
	bool identified = false;
	FILE *f;

	if (s->depends)
		return;
	snprintf(leaf, sizeof(leaf), "%s.tgz", name);
	slot_path(path, sizeof(path), inside, leaf);
	slot_path(conf, sizeof(conf), inside, "pkg_install.conf");
	install_run("/usr/sbin/chroot", root, "/usr/sbin/pkg_admin", "-C", conf,
	    "check-signature", path, (const char *)NULL);
	if (!(s->depends = sl_init()) || !(s->provides = sl_init()))
		err(1, "sl_init");
	if (pipe(fd) || (pid = fork()) < 0)
		err(1, "start pkg_info");
	if (pid == 0) {
		close(fd[0]);
		if (dup2(fd[1], STDOUT_FILENO) < 0)
			_exit(127);
		close(fd[1]);
		execl("/usr/sbin/chroot", "chroot", root, "/usr/sbin/pkg_info",
		    "-C", conf, "-X", path, (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (!(f = fdopen(fd[0], "r")))
		err(1, "pkg_info");
	while (getline(&line, &cap, f) >= 0) {
		StringList *list;
		char *value;

		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "PKGNAME=", 8)) {
			if (identified || strcmp(line + 8, name))
				errx(1, "archive name mismatch: %s", name);
			identified = true;
			continue;
		}
		if (!strncmp(line, "DEPENDS=", 8))
			list = s->depends;
		else if (!strncmp(line, "PROVIDES=", 9))
			list = s->provides;
		else
			continue;
		value = strdup(strchr(line, '=') + 1);
		if (!value)
			err(1, "strdup");
		if (sl_add(list, value) != 0) {
			free(value);
			err(1, "save package metadata");
		}
	}
	finish(f, line);
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			err(1, "waitpid");
	if (!identified || !WIFEXITED(status) || WEXITSTATUS(status))
		errx(1, "cannot inspect %s", name);
}

/* Match the @pkgdep entries that pkg_add checks in each reverse dependency. */
static bool
broken(const char *db, const char *consumer, const struct pkg_change *p)
{
	FILE *f = record(db, consumer, "+CONTENTS", false);
	char *line = NULL;
	size_t cap = 0;
	bool skip = false, conflict = false;

	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "\r\n")] = 0;
		if (skip) {
			skip = false;
			continue;
		}
		skip = !strcmp(line, "@ignore");
		if (!strncmp(line, "@pkgdep ", 8) && matches(line + 8, p->installed) &&
		    !matches(line + 8, p->name)) {
			conflict = true;
			break;
		}
	}
	finish(f, line);
	return conflict;
}

static void
check_consumer(const struct pkg_change *p, const struct pkg_change *q,
    const StringList *depends)
{
	size_t base = strrchr(p->name, '-') - p->name;

	for (size_t i = 0; i < depends->sl_cur; i++) {
		const char *pattern = depends->sl_str[i];
		bool old = matches(pattern, p->installed);
		bool next = matches(pattern, p->name);
		/* A sibling such as lib-tools is distinct from lib. */
		bool same = !strncmp(pattern, p->name, base) &&
		    (strchr("<>=[{", pattern[base]) != NULL ||
		     (pattern[base] == '-' &&
		      (isdigit((unsigned char)pattern[base + 1]) ||
		       strchr("[{?*", pattern[base + 1]) != NULL)));
		if ((old || next || same) && (!next || (q < p && !old)))
			errx(1, "%s: incompatible dependency %s on update to %s",
			    q->name, pattern, p->name);
	}
}

static void
check_providers(const char *db, const struct pkg_change *p, StringList *provides)
{
	FILE *f = record(db, p->installed, "+BUILD_INFO", false);
	char *line = NULL;
	size_t cap = 0;

	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "PROVIDES=", 9) && !sl_find(provides, line + 9))
			errx(1, "%s no longer provides %s", p->name, line + 9);
	}
	finish(f, line);
}

struct pkg_change *
install_pkg_plan(const struct eu_json *packages, const char *root, const char *inside)
{
	char db[MAXPATHLEN];
	struct pkg_change *plan, *p, *q;
	struct summary *info;
	const struct eu_json *row;
	size_t count = 0;

	for (row = packages; row; row = row->next)
		count++;
	plan = calloc(count + 1, sizeof(*plan));
	info = calloc(count, sizeof(*info));
	if (!plan || !info)
		err(1, "package plan");
	p = plan;
	for (row = packages; row; row = row->next, p++) {
		const char *name = install_component(eu_get(row, "name"));
		if (!eu_pkgname(name) || find_base(plan, name))
			errx(1, "invalid or duplicate package: %s", name);
		p->name = name;
		p->manual = eu_get(row, "manual") != NULL;
		p->automatic = !p->manual;
	}
	slot_path(db, sizeof(db), root, "usr/pkg/pkgdb");
	inventory(plan, db);
	for (p = plan; p->name; p++) {
		char *line = NULL;
		size_t cap = 0;
		FILE *f;

		if (!p->installed || !strcmp(p->installed, p->name) ||
		    !(f = record(db, p->installed, "+REQUIRED_BY", true)))
			continue;
		while (getline(&line, &cap, f) >= 0) {
			line[strcspn(line, "\r\n")] = 0;
			if (!eu_pkgname(line))
				errx(1, "invalid reverse dependency of %s", p->installed);
			if (!broken(db, line, p))
				continue;
			q = find_base(plan, line);
			if (!q || !q->installed || strcmp(q->installed, line) ||
			    !strcmp(q->name, line))
				errx(1, "%s requires %s and has no replacement for %s",
				    line, p->installed, p->name);
			inspect(&info[q - plan], root, inside, q->name);
			check_consumer(p, q, info[q - plan].depends);
			if (q > p)
				p->coordinated = true;
		}
		finish(f, line);
		if (p->coordinated) {
			inspect(&info[p - plan], root, inside, p->name);
			check_providers(db, p, info[p - plan].provides);
			/* Earlier entries can introduce a new pin before pkg_add -D. */
			for (q = plan; q < p; q++) {
				inspect(&info[q - plan], root, inside, q->name);
				check_consumer(p, q, info[q - plan].depends);
			}
		}
	}
	for (size_t i = 0; i < count; i++) {
		if (info[i].depends) {
			sl_free(info[i].depends, 1);
			sl_free(info[i].provides, 1);
		}
	}
	free(info);
	return plan;
}
