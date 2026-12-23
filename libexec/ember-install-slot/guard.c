/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Tell what the inactive slot holds before the installer overwrites it.
 *
 * A slot belongs to this installation when it holds the update profile and the
 * records of this disk layout.  Any other content is foreign.  The installer
 * does not overwrite a foreign slot without an explicit option.
 *
 * The update service needs more.  It writes only a slot that the program
 * prepared earlier, or a slot that the profile assigns to it.  An image tool
 * writes no installed.json, so a root from an image is not prepared.
 */
#include <sys/param.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <ufs/ufs/ufsmount.h>

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "install.h"

/*
 * Names the slot that a preparation changes.  The staging script sets it just
 * before the first write.  A power cut leaves it set.
 */
#define WORK_RECORD	"osprep.dat"
#define PROFILE_FILE	"etc/ember-update-profile.json"
#define DATABASE_DIR	"var/db/ember-update"
#define SCAN_LIMIT	100000
#define SHOWN		5

/* What the records in a root say about it. */
enum origin { NOT_OURS, FROM_IMAGE, PREPARED };

struct content {
	const char *state, *reason;
	bool service;
	uint64_t size, used;
	char release[128], commit[41];
	int64_t generation;
	unsigned int unique, packages, scanned;
	char names[SHOWN][MAXPATHLEN];
};

/* A path component that is a link would lead into the running system. */
static int
entry(const char *root, const char *rel, struct stat *st)
{
	char path[MAXPATHLEN], *p;

	if ((size_t)snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    sizeof(path))
		return -1;
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')) != NULL; p++) {
		*p = 0;
		if (lstat(path, st) || !S_ISDIR(st->st_mode))
			return -1;
		*p = '/';
	}
	return lstat(path, st);
}

static struct eu_json *
record(const char *root, const char *rel)
{
	char path[MAXPATHLEN];
	struct stat st;

	if (entry(root, rel, &st) || !S_ISREG(st.st_mode))
		return NULL;
	slot_path(path, sizeof(path), root, rel);
	return eu_json_file(path, 1024 * 1024);
}

static bool
same_text(const struct eu_json *a, const struct eu_json *b)
{
	const char *x = eu_string(a), *y = eu_string(b);

	return x != NULL && y != NULL && strcmp(x, y) == 0;
}

/* The same roots and ESP make a root a slot of this installation. */
static bool
same_layout(const struct slot *s, const struct eu_json *profile)
{
	const struct eu_json *a = eu_get(s->profile, "roots");
	const struct eu_json *b = eu_get(profile, "roots");

	return a != NULL && b != NULL &&
	    same_text(eu_get(a, "A"), eu_get(b, "A")) &&
	    same_text(eu_get(a, "B"), eu_get(b, "B")) &&
	    same_text(eu_get(s->profile, "esp"), eu_get(profile, "esp"));
}

static enum origin
identify(const struct slot *s, const char *root, struct content *c)
{
	static const char *const records[] = {
		DATABASE_DIR "/installed.json", DATABASE_DIR "/os-release.json"
	};
	static const char *const generations[] = { "os_generation", "generation" };
	struct eu_json *profile = record(root, PROFILE_FILE);
	enum origin found = NOT_OURS;
	char path[MAXPATHLEN];
	struct stat st;
	FILE *f;

	for (size_t i = 0; i < __arraycount(records) && found == NOT_OURS;
	    i++) {
		struct eu_json *r = record(root, records[i]);
		if (r == NULL)
			continue;
		found = i == 0 ? PREPARED : FROM_IMAGE;
		const struct eu_json *g = eu_get(r, generations[i]);
		const char *commit = eu_string(eu_get(r, "os_commit"));
		if (g != NULL && g->type == EU_INTEGER)
			c->generation = g->integer;
		if (commit != NULL)
			strlcpy(c->commit, commit, sizeof(c->commit));
		eu_json_free(r);
	}
	if (!entry(root, "etc/release", &st) && S_ISREG(st.st_mode)) {
		slot_path(path, sizeof(path), root, "etc/release");
		if ((f = fopen(path, "r")) != NULL) {
			if (fgets(c->release, sizeof(c->release), f) != NULL)
				c->release[strcspn(c->release, "\r\n")] = 0;
			(void)fclose(f);
		}
	}
	if (profile == NULL || !same_layout(s, profile))
		found = NOT_OURS;
	eu_json_free(profile);
	return found;
}

/* The owner can give a slot to the update service in the profile. */
static bool
assigned(const struct slot *s, int dest)
{
	const struct eu_json *list = eu_get(s->profile, "service_slots");
	const char name[2] = { (char)('A' + dest), 0 };

	if (list == NULL || list->type != EU_ARRAY)
		return false;
	for (const struct eu_json *n = list->child; n != NULL; n = n->next)
		if (eu_string(n) != NULL && strcmp(eu_string(n), name) == 0)
			return true;
	return false;
}

/* Count the files that the slot has and the running system does not have. */
static void
scan(const char *root, const char *rel, dev_t dev, struct content *c)
{
	char path[MAXPATHLEN], child[MAXPATHLEN], here[MAXPATHLEN];
	struct dirent *d;
	struct stat st, running;
	DIR *dir;

	if ((size_t)snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    sizeof(path) || (dir = opendir(path)) == NULL)
		return;
	while ((d = readdir(dir)) != NULL && c->scanned < SCAN_LIMIT) {
		if (!strcmp(d->d_name, ".") || !strcmp(d->d_name, ".."))
			continue;
		if ((size_t)snprintf(child, sizeof(child), "%s/%s", rel,
		    d->d_name) >= sizeof(child) ||
		    fstatat(dirfd(dir), d->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
		    st.st_dev != dev)
			continue;
		c->scanned++;
		if (S_ISDIR(st.st_mode)) {
			scan(root, child, dev, c);
			continue;
		}
		(void)snprintf(here, sizeof(here), "/%s", child);
		if (lstat(here, &running) == 0 || errno != ENOENT)
			continue;
		if (c->unique < SHOWN)
			strlcpy(c->names[c->unique], here, sizeof(c->names[0]));
		c->unique++;
	}
	(void)closedir(dir);
}

static void
scan_packages(const char *root, struct content *c)
{
	char path[MAXPATHLEN], here[MAXPATHLEN];
	struct dirent *d;
	struct stat st;
	DIR *dir;

	if (entry(root, "usr/pkg/pkgdb", &st) || !S_ISDIR(st.st_mode))
		return;
	slot_path(path, sizeof(path), root, "usr/pkg/pkgdb");
	if ((dir = opendir(path)) == NULL)
		return;
	while ((d = readdir(dir)) != NULL) {
		if (d->d_name[0] == '.' || d->d_type != DT_DIR)
			continue;
		if ((size_t)snprintf(here, sizeof(here), "/usr/pkg/pkgdb/%s",
		    d->d_name) < sizeof(here) &&
		    lstat(here, &st) && errno == ENOENT)
			c->packages++;
	}
	(void)closedir(dir);
}

static bool
empty_tree(const char *root)
{
	struct dirent *d;
	bool empty = true;
	DIR *dir;

	if ((dir = opendir(root)) == NULL)
		return false;
	while ((d = readdir(dir)) != NULL)
		if (strcmp(d->d_name, ".") && strcmp(d->d_name, "..") &&
		    strcmp(d->d_name, "lost+found"))
			empty = false;
	(void)closedir(dir);
	return empty;
}

/* A partition that never held a file system starts with zeros. */
static bool
blank(const char *device)
{
	static char buf[64 * 1024];
	int fd = open(device, O_RDONLY | O_CLOEXEC);
	bool zero = fd >= 0;

	for (int i = 0; zero && i < 16; i++) {
		if (read(fd, buf, sizeof(buf)) != sizeof(buf))
			zero = false;
		for (size_t j = 0; zero && j < sizeof(buf); j++)
			zero = buf[j] == 0;
	}
	if (fd >= 0)
		(void)close(fd);
	return zero;
}

static void
inspect(const struct slot *s, int dest, struct content *c)
{
	char mnt[] = "/var/tmp/ember-inspect.XXXXXXXX";
	struct ufs_args args;
	struct statvfs fs;
	struct stat st;
	off_t bytes = 0;
	int fd;

	memset(c, 0, sizeof(*c));
	bool ours = slot_marker_read(s, WORK_RECORD) == dest;
	c->service = ours || assigned(s, dest);
	if (s->mounted[dest])
		errx(1, "slot %c is mounted; unmount it first", 'A' + dest);
	if ((fd = open(s->device[dest], O_RDONLY | O_CLOEXEC)) >= 0) {
		if (ioctl(fd, DIOCGMEDIASIZE, &bytes) == 0)
			c->size = (uint64_t)bytes;
		(void)close(fd);
	}
	c->state = "foreign";
	if (mkdtemp(mnt) == NULL)
		err(1, "make a mount point");
	memset(&args, 0, sizeof(args));
	args.fspec = __UNCONST(s->device[dest]);
	if (mount(MOUNT_FFS, mnt, MNT_RDONLY | MNT_NODEV | MNT_NOEXEC |
	    MNT_NOSUID, &args, sizeof(args)) == -1) {
		if (blank(s->device[dest])) {
			c->state = "empty";
			c->reason = "no file system";
		} else if (ours) {
			c->state = "own";
			c->reason = "an unfinished preparation";
		} else
			c->reason = "no file system that the program can read";
		(void)rmdir(mnt);
		return;
	}
	/* No err() from here: the mount must not stay behind. */
	if (statvfs(mnt, &fs) == 0)
		c->used = (uint64_t)(fs.f_blocks - fs.f_bfree) * fs.f_frsize;
	if (empty_tree(mnt)) {
		c->state = "empty";
		c->reason = "an empty file system";
	} else {
		enum origin origin = identify(s, mnt, c);
		if (ours) {
			c->state = "own";
			c->reason = "an unfinished preparation";
		} else if (origin == PREPARED) {
			c->state = "own";
			c->reason = "a system that ember-update prepared";
			c->service = true;
		} else if (origin == FROM_IMAGE) {
			c->state = "own";
			c->reason = "a system of this installation from an "
			    "image";
		} else {
			c->reason = "a system that ember-update did not "
			    "install";
			c->service = false;
		}
	}
	if (stat(mnt, &st) == 0) {
		static const char *const user[] = {
			"home", "root", "usr/local", "srv", "opt", "data"
		};
		struct stat sub;
		for (size_t i = 0; i < __arraycount(user); i++)
			if (!entry(mnt, user[i], &sub) && S_ISDIR(sub.st_mode))
				scan(mnt, user[i], st.st_dev, c);
		scan_packages(mnt, c);
	}
	if (unmount(mnt, 0) || rmdir(mnt))
		warn("cannot unmount %s", mnt);
}

static void
quoted(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		unsigned char ch = (unsigned char)*s;
		if (ch == '"' || ch == '\\')
			printf("\\%c", ch);
		else if (ch < 0x20 || ch >= 0x7f)
			putchar('?');
		else
			putchar(ch);
	}
	putchar('"');
}

/* Print the content of a slot as one JSON object. */
void
install_inspect(const struct slot *s, int dest)
{
	struct content c;

	inspect(s, dest, &c);
	printf("{\"slot\":\"%c\",\"device\":", 'A' + dest);
	quoted(s->device[dest]);
	printf(",\"label\":");
	quoted(s->label[dest]);
	printf(",\"state\":\"%s\",\"service\":%s,\"reason\":\"%s\",\"size\":%"
	    PRIu64 ",\"used\":%" PRIu64 ",\"release\":", c.state,
	    c.service && strcmp(c.state, "foreign") ? "true" : "false",
	    c.reason, c.size, c.used);
	quoted(c.release);
	printf(",\"generation\":%" PRId64 ",\"commit\":", c.generation);
	quoted(c.commit);
	printf(",\"packages_only_there\":%u,\"files_only_there\":%u,\"examples\":[",
	    c.packages, c.unique);
	for (unsigned int i = 0; i < c.unique && i < SHOWN; i++) {
		if (i)
			putchar(',');
		quoted(c.names[i]);
	}
	puts("]}");
	if (fflush(stdout))
		err(1, "output");
}

/*
 * Stop before the first write to a foreign slot.  Tell the staging script where
 * to record that it changes the slot.
 */
void
install_claim(const struct slot *s, int dest, bool overwrite_foreign)
{
	struct content c;
	char path[MAXPATHLEN], name[2] = { (char)('A' + dest), 0 };

	inspect(s, dest, &c);
	if (!strcmp(c.state, "foreign") && !overwrite_foreign)
		errx(1, "slot %c is protected: %s", 'A' + dest, c.reason);
	slot_path(path, sizeof(path), s->markers, WORK_RECORD);
	if (setenv("EMBER_SLOT_RECORD", path, 1) ||
	    setenv("EMBER_SLOT", name, 1))
		err(1, "environment");
}

/* The receipt now describes the slot. */
void
install_release_claim(const struct slot *s)
{
	slot_record_create(s, WORK_RECORD, "-\n");
}
