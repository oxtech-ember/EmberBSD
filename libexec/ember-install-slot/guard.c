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
 *
 * The other slot is the previous system while nothing wrote it since it made
 * the running system.  A rollback starts it as an ordinary trial.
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
#include <sha2.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <util.h>

#include "install.h"
#include "local.h"

/*
 * Names the slot that a preparation changes.  The staging script sets it just
 * before the first write.  A power cut leaves it set.
 */
#define WORK_RECORD	"osprep.dat"
/* Names a previous system that a rollback made ready for its trial. */
#define RETURN_RECORD	"var/db/ember-update/rollback.json"
#define PROFILE_FILE	"etc/ember-update-profile.json"
#define DATABASE_DIR	"var/db/ember-update"
#define SCAN_LIMIT	100000
#define SHOWN		5
#define RECORD_LIMIT	(1024 * 1024)

/* What the records in a root say about it. */
enum origin { NOT_OURS, FROM_IMAGE, PREPARED };

struct content {
	const char *state, *reason;
	bool service, previous, health_timeout, incomplete;
	uint64_t size, used;
	char release[128], commit[41];
	char plan_sha256[SHA256_DIGEST_STRING_LENGTH];
	char health_sha256[SHA256_DIGEST_STRING_LENGTH];
	int64_t generation, date;
	unsigned int unique, packages, scanned;
	char names[SHOWN][MAXPATHLEN];
};

/* A path component that is a link would lead into the running system. */
static int
slot_entry(const char *root, const char *rel, struct stat *st, bool trusted)
{
	char path[MAXPATHLEN], *p;

	if (trusted && (lstat(root, st) || !S_ISDIR(st->st_mode) ||
	    st->st_uid != 0 || (st->st_mode & 022)))
		return -1;
	if ((size_t)snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    sizeof(path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')) != NULL; p++) {
		*p = 0;
		if (lstat(path, st))
			return -1;
		if (!S_ISDIR(st->st_mode)) {
			errno = ENOTDIR;
			return -1;
		}
		if (trusted && (st->st_uid != 0 || (st->st_mode & 022)))
			return -1;
		*p = '/';
	}
	return lstat(path, st);
}

static int
entry(const char *root, const char *rel, struct stat *st)
{
	return slot_entry(root, rel, st, false);
}

/* These paths have fixed components on the read-only inactive root. */
static bool
inspect_file(const char *root, const char *rel, bool executable, char *path,
    struct timespec *mtime)
{
	struct stat st;

	if (slot_entry(root, rel, &st, true) || !S_ISREG(st.st_mode) ||
	    st.st_uid != 0 || (st.st_mode & 022) || st.st_size <= 0 ||
	    st.st_size > RECORD_LIMIT || (executable &&
	    (!(st.st_mode & S_IXUSR) || (st.st_mode & (S_ISUID | S_ISGID)))))
		return false;
	slot_path(path, MAXPATHLEN, root, rel);
	if (mtime != NULL)
		*mtime = st.st_mtim;
	return true;
}

static bool
health_digest(const char *root, char *digest)
{
	char path[MAXPATHLEN];

	return inspect_file(root, "etc/ember-os-health", true, path, NULL) &&
	    SHA256_File(path, digest) != NULL;
}

static bool
state_text(const struct eu_json *state, const char *key, const char *value)
{
	const char *actual = eu_string(eu_get(state, key));

	return actual != NULL && strcmp(actual, value) == 0;
}

static void
inspect_health(const char *root, struct content *c, int dest, int running)
{
	char path[MAXPATHLEN];
	char trial[2] = { (char)('A' + dest), 0 };
	char confirmed[2] = { (char)('A' + running), 0 };
	struct timespec installed, journal;

	if (!inspect_file(root, PROFILE_FILE, false, path, NULL) ||
	    !inspect_file(root, DATABASE_DIR "/installed.json", false, path,
	    &installed) || SHA256_File(path, c->plan_sha256) == NULL) {
		c->plan_sha256[0] = '\0';
		return;
	}
	if (!health_digest(root, c->health_sha256))
		c->health_sha256[0] = '\0';
	if (!inspect_file(root, DATABASE_DIR "/state.json", false, path, &journal) ||
	    !timespeccmp(&journal, &installed, >))
		return;

	struct eu_json *state = eu_json_file(path, RECORD_LIMIT);
	const struct eu_json *attempt = eu_get(state, "attempt");
	c->health_timeout = state_text(state, "schema", "emberbsd.update-state.v1") &&
	    state_text(state, "running_slot", trial) &&
	    state_text(state, "confirmed_slot", confirmed) &&
	    state_text(attempt, "slot", trial) &&
	    state_text(attempt, "sha256", c->plan_sha256) &&
	    state_text(state, "status", "error") &&
	    state_text(state, "last_error", "trial health check timed out");
	eu_json_free(state);
}

static struct eu_json *
record(const char *root, const char *rel)
{
	char path[MAXPATHLEN];
	struct stat st;

	if (entry(root, rel, &st) || !S_ISREG(st.st_mode))
		return NULL;
	slot_path(path, sizeof(path), root, rel);
	return eu_json_file(path, RECORD_LIMIT);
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
		const struct eu_json *image = eu_get(r, "from_image");
		found = i == 0 && (image == NULL || image->type != EU_BOOL ||
		    !image->integer) ? PREPARED : FROM_IMAGE;
		if (!entry(root, records[i], &st))
			c->date = st.st_mtime;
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

/* Compare symlinks by their stored targets, without opening either target. */
static int
user_file_equal(const char *slot, const char *running, mode_t left, mode_t right)
{
	char a[MAXPATHLEN], b[MAXPATHLEN];
	ssize_t n, m;

	if ((left & S_IFMT) != (right & S_IFMT))
		return 0;
	if (S_ISREG(left))
		return install_files_equal(slot, running);
	if (!S_ISLNK(left))
		return -1;

	n = readlink(slot, a, sizeof(a));
	m = readlink(running, b, sizeof(b));
	if (n < 0 || m < 0 || (size_t)n == sizeof(a) || (size_t)m == sizeof(b))
		return -1;
	return n == m && memcmp(a, b, (size_t)n) == 0;
}

/* Count files that would be lost. Compare common paths only for a retry. */
static void
scan(const char *root, const char *active, const char *rel, dev_t dev,
    struct content *c, bool compare)
{
	char path[MAXPATHLEN], child[MAXPATHLEN], here[MAXPATHLEN];
	char copy[MAXPATHLEN];
	struct dirent *d;
	struct stat st, running;
	DIR *dir;

	if ((size_t)snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    sizeof(path) || (dir = opendir(path)) == NULL) {
		c->incomplete = true;
		return;
	}
	for (;;) {
		if (compare && (c->incomplete || c->unique))
			break;
		errno = 0;
		d = readdir(dir);
		if (d == NULL) {
			if (errno != 0)
				c->incomplete = true;
			break;
		}
		if (c->scanned >= SCAN_LIMIT) {
			c->incomplete = true;
			break;
		}
		if (!strcmp(d->d_name, ".") || !strcmp(d->d_name, ".."))
			continue;
		if ((size_t)snprintf(child, sizeof(child), "%s/%s", rel,
		    d->d_name) >= sizeof(child) ||
		    fstatat(dirfd(dir), d->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
		    st.st_dev != dev) {
			c->incomplete = true;
			continue;
		}
		c->scanned++;
		if (!compare && S_ISDIR(st.st_mode)) {
			scan(root, active, child, dev, c, false);
			continue;
		}
		if ((size_t)snprintf(here, sizeof(here), "%s/%s",
		    strcmp(active, "/") ? active : "", child) >= sizeof(here)) {
			c->incomplete = true;
			if (compare)
				break;
		}
		errno = 0;
		/* Only resolve common files below root-controlled directories. */
		int status = compare ? slot_entry(active, child, &running, true) :
		    lstat(here, &running);
		if (status == 0) {
			if (!compare)
				continue;
			if (running.st_uid != 0 ||
			    (!S_ISLNK(running.st_mode) && (running.st_mode & 022))) {
				c->incomplete = true;
				break;
			}
			if (S_ISDIR(st.st_mode) && S_ISDIR(running.st_mode)) {
				scan(root, active, child, dev, c, true);
				continue;
			}
			if ((size_t)snprintf(copy, sizeof(copy), "%s/%s", root,
			    child) >= sizeof(copy)) {
				c->incomplete = true;
				break;
			}
			int equal = user_file_equal(copy, here, st.st_mode,
			    running.st_mode);
			if (equal < 0) {
				c->incomplete = true;
				break;
			}
			if (equal)
				continue;
		} else if (errno != ENOENT) {
			c->incomplete = true;
			continue;
		}
		if (c->unique < SHOWN)
			strlcpy(c->names[c->unique], here, sizeof(c->names[0]));
		c->unique++;
	}
	if (closedir(dir) != 0)
		c->incomplete = true;
}

static void
scan_packages(const char *root, struct content *c)
{
	char path[MAXPATHLEN], here[MAXPATHLEN];
	struct dirent *d;
	struct stat st;
	DIR *dir;

	errno = 0;
	if (entry(root, "usr/pkg/pkgdb", &st)) {
		if (errno != ENOENT)
			c->incomplete = true;
		return;
	}
	if (!S_ISDIR(st.st_mode)) {
		c->incomplete = true;
		return;
	}
	slot_path(path, sizeof(path), root, "usr/pkg/pkgdb");
	if ((dir = opendir(path)) == NULL) {
		c->incomplete = true;
		return;
	}
	for (;;) {
		errno = 0;
		d = readdir(dir);
		if (d == NULL) {
			if (errno != 0)
				c->incomplete = true;
			break;
		}
		if (d->d_name[0] == '.')
			continue;
		if (d->d_type == DT_UNKNOWN)
			c->incomplete = true;
		if (d->d_type != DT_DIR)
			continue;
		if ((size_t)snprintf(here, sizeof(here), "/usr/pkg/pkgdb/%s",
		    d->d_name) >= sizeof(here)) {
			c->incomplete = true;
			continue;
		}
		if (lstat(here, &st) == 0)
			continue;
		if (errno == ENOENT)
			c->packages++;
		else
			c->incomplete = true;
	}
	if (closedir(dir) != 0)
		c->incomplete = true;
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

/*
 * The last preparation made the running system from the other slot, so that
 * slot still holds what it was.  A rollback that did not pass its trial can
 * start again.
 */
static bool
unwritten(const struct slot *s, int dest)
{
	struct eu_json *r;
	const char *name, *sha;
	bool again;

	if (slot_marker_read(s, WORK_RECORD) == dest)
		return false;
	if (s->prepared == s->running)
		return true;
	if (s->prepared != dest || (r = record("/", RETURN_RECORD)) == NULL)
		return false;
	name = eu_string(eu_get(r, "slot"));
	sha = eu_string(eu_get(r, "sha256"));
	again = name != NULL && name[0] == 'A' + dest && name[1] == 0 &&
	    sha != NULL && strcmp(sha, s->digest) == 0;
	eu_json_free(r);
	return again;
}

/* A trial needs a kernel, the files that confirm it, and its boot files. */
static const char *
unbootable(const struct slot *s, int dest, const char *root)
{
	static const char *const needed[] = {
		"netbsd", "sbin/init", "usr/sbin/ember-update",
		"etc/rc.d/ember_update", "usr/libexec/ember-os-slot",
		DATABASE_DIR "/os-release.json"
	};
	struct stat st;
	char menu[MAXPATHLEN];

	for (size_t i = 0; i < __arraycount(needed); i++)
		if (entry(root, needed[i], &st) || !S_ISREG(st.st_mode) ||
		    st.st_size == 0)
			return "a required file is missing";
	if (s->efi) {
		(void)snprintf(menu, sizeof(menu), "%s/boot-%c.cfg",
		    s->markers, 'a' + dest);
		if (lstat(menu, &st) || !S_ISREG(st.st_mode))
			return "its boot menu is missing";
	} else if (!loader_present(s, dest))
		return "its boot files are missing";
	return NULL;
}

static void
inspect(const struct slot *s, int dest, struct content *c, bool health,
    bool compare)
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
		if (health && !ours && origin == PREPARED && s->next < 0 &&
		    s->running == (s->good >= 0 ? s->good : s->back))
			inspect_health(mnt, c, dest, s->running);
		c->previous = !ours && origin != NOT_OURS &&
		    unwritten(s, dest) && unbootable(s, dest, mnt) == NULL;
	}
	if (stat(mnt, &st) == 0) {
		static const char *const user[] = {
			"home", "root", "usr/local", "srv", "opt", "data"
		};
		struct stat sub;
		for (size_t i = 0; i < __arraycount(user); i++) {
			errno = 0;
			if (entry(mnt, user[i], &sub)) {
				if (errno != ENOENT)
					c->incomplete = true;
			} else if (S_ISDIR(sub.st_mode)) {
				if (compare) {
					struct stat running;
					if (slot_entry("/", user[i], &running, true) ||
					    !S_ISDIR(running.st_mode) || running.st_uid != 0 ||
					    (running.st_mode & 022)) {
						c->incomplete = true;
						break;
					}
				}
				scan(mnt, "/", user[i], st.st_dev, c, compare);
				if (compare && (c->incomplete || c->unique))
					break;
			} else {
				c->incomplete = true;
			}
		}
		scan_packages(mnt, c);
	} else {
		c->incomplete = true;
	}
	if (unmount(mnt, 0) || rmdir(mnt)) {
		c->incomplete = true;
		warn("cannot unmount %s", mnt);
	}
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

	inspect(s, dest, &c, true, false);
	printf("{\"slot\":\"%c\",\"device\":", 'A' + dest);
	quoted(s->device[dest]);
	printf(",\"label\":");
	quoted(s->label[dest]);
	printf(",\"state\":\"%s\",\"service\":%s,\"previous\":%s,\"reason\":"
	    "\"%s\",\"date\":%" PRId64 ",\"size\":%" PRIu64 ",\"used\":%" PRIu64
	    ",\"release\":", c.state,
	    c.service && strcmp(c.state, "foreign") ? "true" : "false",
	    c.previous ? "true" : "false", c.reason, c.date, c.size, c.used);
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
	putchar(']');
	if (c.plan_sha256[0]) {
		printf(",\"plan_sha256\":");
		quoted(c.plan_sha256);
	}
	if (c.health_sha256[0]) {
		printf(",\"health_sha256\":");
		quoted(c.health_sha256);
	}
	printf(",\"health_timeout\":%s}\n", c.health_timeout ? "true" : "false");
	if (fflush(stdout))
		err(1, "output");
}

/*
 * Stop before the first write to a foreign slot.  Tell the staging script where
 * to record that it changes the slot.
 */
void
install_claim(const struct slot *s, int dest, bool overwrite_foreign,
    const char *plan, const char *health)
{
	struct content c;
	char path[MAXPATHLEN], name[2] = { (char)('A' + dest), 0 };

	inspect(s, dest, &c, health != NULL, health != NULL);
	if (health != NULL) {
		char current[SHA256_DIGEST_STRING_LENGTH];

		if (plan == NULL || c.incomplete || c.unique || c.packages ||
		    strcmp(c.state, "own") || c.previous || s->prepared != dest ||
		    !slot_hash(plan) || strcmp(plan, s->digest) ||
		    strcmp(plan, c.plan_sha256) || !c.health_timeout ||
		    !slot_hash(c.health_sha256) || !strcmp(health, c.health_sha256) ||
		    !health_digest("/", current) || strcmp(health, current))
			errx(1, "slot %c no longer qualifies for an application retry",
			    'A' + dest);
	}
	if (!strcmp(c.state, "foreign") && !overwrite_foreign)
		errx(1, "slot %c is protected: %s", 'A' + dest, c.reason);
	/* A new content of the slot is not the previous system. */
	if (unlink("/" RETURN_RECORD) && errno != ENOENT)
		err(1, "/" RETURN_RECORD);
	slot_path(path, sizeof(path), s->markers, WORK_RECORD);
	if (setenv("EMBER_SLOT_RECORD", path, 1) ||
	    setenv("EMBER_SLOT", name, 1))
		err(1, "environment");
}

void
install_arm_repaired(struct slot *s, int dest)
{
	struct content c;
	char path[MAXPATHLEN], current[SHA256_DIGEST_STRING_LENGTH];
	char name[2] = { (char)('A' + dest), 0 };

	inspect(s, dest, &c, true, true);
	if (c.incomplete || c.unique || c.packages || strcmp(c.state, "own") ||
	    c.previous || c.health_timeout || s->prepared != dest ||
	    !slot_hash(c.plan_sha256) || strcmp(c.plan_sha256, s->digest) ||
	    !slot_hash(c.health_sha256) || !health_digest("/", current) ||
	    strcmp(c.health_sha256, current) ||
	    !inspect_file("/", DATABASE_DIR "/attempt.json", false, path, NULL))
		errx(1, "slot %c no longer qualifies for a repaired trial", 'A' + dest);

	struct eu_json *attempt = eu_json_file(path, RECORD_LIMIT);
	const struct eu_json *generation = eu_get(attempt, "os_generation");
	bool prepared = state_text(attempt, "phase", "prepared") &&
	    state_text(attempt, "slot", name) &&
	    state_text(attempt, "sha256", s->digest) &&
	    state_text(attempt, "health_sha256", current) &&
	    generation != NULL && generation->type == EU_INTEGER &&
	    generation->integer == 0;

	eu_json_free(attempt);
	if (!prepared)
		errx(1, "slot %c does not match the repaired application attempt",
		    'A' + dest);
	slot_arm(s, dest);
}

/* The receipt now describes the slot. */
void
install_release_claim(const struct slot *s)
{
	slot_record_create(s, WORK_RECORD, "-\n");
}

static char previous_root[] = "/var/tmp/ember-rollback.XXXXXXXX";
static bool previous_mounted;

static void
release_previous(void)
{
	if (previous_mounted && unmount(previous_root, 0))
		warn("cannot unmount %s", previous_root);
	else
		(void)rmdir(previous_root);
	previous_mounted = false;
}

static int64_t
generation_of(const struct eu_json *r)
{
	const struct eu_json *g = eu_get(r, "generation");

	return g != NULL && g->type == EU_INTEGER && g->integer >= 0 ?
	    g->integer : -1;
}

static void
previous_path(char *path, const char *rel)
{
	slot_path(path, MAXPATHLEN, previous_root, rel);
}

static void
save(const char *rel, const struct eu_json *value)
{
	char path[MAXPATHLEN];

	previous_path(path, rel);
	if (eu_save(path, value, 0600))
		err(1, "cannot write %s", rel);
}

static void
discard(const char *rel)
{
	char path[MAXPATHLEN];

	previous_path(path, rel);
	if (unlink(path) && errno != ENOENT)
		err(1, "cannot remove %s", rel);
}

/*
 * A root from an image has no installation plan.  The trial confirmation
 * needs one that names what the root holds.
 */
static void
image_plan(const struct eu_json *profile, const struct eu_json *receipt)
{
	const struct eu_json *target = eu_get(profile, "target");
	struct eu_json *plan = eu_new(EU_OBJECT), *copy = eu_new(EU_OBJECT);

	if (target == NULL || target->type != EU_OBJECT)
		errx(1, "the previous system has no target in its profile");
	for (const struct eu_json *p = target->child; p; p = p->next)
		eu_put(copy, p->key, eu_text(field(target, p->key)));
	eu_put(plan, "schema", eu_text("emberbsd.install-plan.v1"));
	eu_put(plan, "profile", eu_text(field(profile, "profile")));
	eu_put(plan, "target", copy);
	eu_put(plan, "os_generation", eu_int(generation_of(receipt)));
	eu_put(plan, "os_commit", eu_text(field(receipt, "os_commit")));
	eu_put(plan, "os_update_sha256", eu_new(EU_NULL));
	/* The root stays an image root: the service does not write it. */
	eu_put(plan, "from_image", eu_bool(true));
	save(DATABASE_DIR "/installed.json", plan);
	eu_json_free(plan);
}

/*
 * The trial confirmation compares the kernel and the records.  Refuse a root
 * that cannot pass it, before the restart.
 */
static void
check_records(const struct eu_json *profile, const struct eu_json *receipt)
{
	struct eu_json *plan = record(previous_root,
	    DATABASE_DIR "/installed.json");
	const char *schema = plan == NULL ? NULL :
	    eu_string(eu_get(plan, "schema"));
	const struct eu_json *g = plan == NULL ? NULL :
	    eu_get(plan, "os_generation");
	struct stat st;

	if (schema != NULL && !strcmp(schema, "emberbsd.install-plan.v1") &&
	    (g == NULL || g->type != EU_INTEGER ||
	    g->integer != generation_of(receipt)))
		errx(1, "the OS records of the previous system disagree");
	eu_json_free(plan);
	if (entry(previous_root, DATABASE_DIR "/local-kernel.json", &st))
		install_check_kernel(previous_root, "netbsd",
		    field(receipt, "os_commit"), field(profile, "kernel"), 0);
}

/*
 * The previous system must not take again what it is rolled back from: it
 * rejects the newer OS generation, and its service waits for the owner.
 */
static void
leave_newer(const struct eu_json *profile, const struct eu_json *receipt)
{
	struct eu_json *running = record("/", DATABASE_DIR "/os-release.json");
	struct eu_json *bad = record(previous_root, DATABASE_DIR "/os-bad.json");
	int64_t here, there = generation_of(receipt);

	if (running == NULL || (here = generation_of(running)) < 0 || there < 0)
		errx(1, "cannot compare the OS generations");
	if (here >= there) {
		struct eu_json *hold = eu_new(EU_OBJECT);
		eu_put(hold, "generation", eu_int(here));
		save(DATABASE_DIR "/hold.json", hold);
		eu_json_free(hold);
	} else
		discard(DATABASE_DIR "/hold.json");
	/* The generations of two profiles belong to different channels. */
	if (here > there && same_text(eu_get(running, "profile"),
	    eu_get(profile, "profile")) &&
	    (bad == NULL || generation_of(bad) < here)) {
		struct eu_json *floor = eu_new(EU_OBJECT);
		eu_put(floor, "profile", eu_text(field(profile, "profile")));
		eu_put(floor, "generation", eu_int(here));
		save(DATABASE_DIR "/os-bad.json", floor);
		eu_json_free(floor);
	}
	eu_json_free(running);
	eu_json_free(bad);
}

/*
 * Make the previous system ready for a trial.  Only its update records and, for
 * an older client, the setting of its update service change.  The caller arms
 * the trial.
 */
void
install_revert(const struct slot *s, int dest)
{
	char raw[MAXPATHLEN], path[MAXPATHLEN], sha[SHA256_DIGEST_STRING_LENGTH];
	struct eu_json *profile, *receipt, *back;
	struct ufs_args args;
	struct stat st;
	const char *reason;

	if (!unwritten(s, dest))
		errx(1, "slot %c does not hold the previous system", 'A' + dest);
	if (getdiskrawname(raw, sizeof(raw), s->device[dest]) == NULL)
		err(1, "raw device of %s", s->device[dest]);
	install_run("/sbin/fsck_ffs", "-p", raw, (const char *)NULL);
	if (mkdtemp(previous_root) == NULL || atexit(release_previous))
		err(1, "make a mount point");
	memset(&args, 0, sizeof(args));
	args.fspec = __UNCONST(s->device[dest]);
	if (mount(MOUNT_FFS, previous_root, MNT_NODEV | MNT_NOEXEC | MNT_NOSUID,
	    &args, sizeof(args)))
		err(1, "mount slot %c", 'A' + dest);
	previous_mounted = true;

	previous_path(path, PROFILE_FILE);
	profile = slot_profile_file(path);
	if (!same_layout(s, profile))
		errx(1, "slot %c is not of this installation", 'A' + dest);
	slot_check_machine(profile);
	if ((reason = unbootable(s, dest, previous_root)) != NULL)
		errx(1, "slot %c cannot start: %s", 'A' + dest, reason);
	if (entry(previous_root, DATABASE_DIR, &st) || !S_ISDIR(st.st_mode) ||
	    (receipt = record(previous_root,
	    DATABASE_DIR "/os-release.json")) == NULL ||
	    generation_of(receipt) < 0 ||
	    !same_text(eu_get(receipt, "profile"), eu_get(profile, "profile")))
		errx(1, "slot %c has no valid OS record", 'A' + dest);

	check_records(profile, receipt);
	if (entry(previous_root, DATABASE_DIR "/installed.json", &st))
		image_plan(profile, receipt);
	leave_newer(profile, receipt);
	if (!install_client_holds(previous_root)) {
		install_mkdirs(previous_root, "etc/rc.conf.d");
		install_stop_old_service(previous_root);
		warnx("the update service of slot %c is older and would "
		    "overwrite this system; it is off there "
		    "(see /etc/rc.conf.d/ember_update)", 'A' + dest);
	}
	/* Its own unfinished records describe the time before the update. */
	discard(DATABASE_DIR "/attempt.json");
	discard(DATABASE_DIR "/confirm.json");
	previous_path(path, DATABASE_DIR "/installed.json");
	if (SHA256_File(path, sha) == NULL)
		err(1, "installation plan of slot %c", 'A' + dest);
	eu_json_free(profile);
	eu_json_free(receipt);
	if (unmount(previous_root, 0))
		err(1, "unmount %s", previous_root);
	previous_mounted = false;

	/* Name the slot here before the loader record does. */
	back = eu_new(EU_OBJECT);
	eu_put(back, "slot", eu_text(dest ? "B" : "A"));
	eu_put(back, "sha256", eu_text(sha));
	if (eu_save("/" RETURN_RECORD, back, 0600))
		err(1, "cannot write /" RETURN_RECORD);
	eu_json_free(back);
	if (s->good != s->running)
		slot_marker(s, "osgood.dat", s->running);
	if (s->back != s->running)
		slot_marker(s, "osback.dat", s->running);
	slot_receipt(s, dest, sha);
}
