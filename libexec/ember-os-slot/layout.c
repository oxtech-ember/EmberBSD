/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/disk.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <util.h>

#include "slot.h"
#include "profile.h"

#define PROFILE "/etc/ember-update-profile.json"

void
slot_path(char *dst, size_t cap, const char *dir, const char *leaf)
{
	int n = snprintf(dst, cap, "%s%s%s", dir, !strcmp(dir, "/") ? "" : "/", leaf);
	if (n < 0 || (size_t)n >= cap)
		errx(1, "path too long: %s", leaf);
}

const char *
field(const struct eu_json *obj, const char *key)
{
	const char *v = eu_string(eu_get(obj, key));
	if (v == NULL || *v == '\0')
		errx(1, "invalid field: %s", key);
	return v;
}

void
slot_lock(void)
{
	int fd =
	    open("/var/run/ember-slot-io.lock", O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 077))
		errx(1, "unsafe slot lock");
	if (flock(fd, LOCK_EX | LOCK_NB))
		err(1, "slot operation in progress");
}

int
slot_id(const char *s)
{
	if (s != NULL && s[0] != '\0' && s[1] == '\0') {
		if (*s == 'A')
			return 0;
		if (*s == 'B')
			return 1;
	}
	errx(1, "expected slot A or B");
}

int
slot_hash(const char *s)
{
	return s != NULL && strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64;
}

/* One more byte than the largest valid record distinguishes truncated reads. */
static ssize_t
record(const struct slot *s, const char *leaf, char *buf, size_t cap)
{
	char path[MAXPATHLEN];
	int fd;
	ssize_t n;

	slot_path(path, sizeof(path), s->markers, leaf);
	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd == -1 && errno == ENOENT)
		return 0;
	if (fd == -1 || (n = read(fd, buf, cap)) < 0)
		err(1, "%s", path);
	if (close(fd) != 0)
		err(1, "%s", path);
	return n;
}

static int
marker(const struct slot *s, const char *leaf)
{
	char b[2];
	return record(s, leaf, b, sizeof(b)) == 1 && (*b == 'A' || *b == 'B') ? *b - 'A' : -1;
}

int
slot_marker_read(const struct slot *s, const char *leaf)
{
	char b[3];
	ssize_t n = record(s, leaf, b, sizeof(b));

	if (n < 1 || n > 2 || (*b != 'A' && *b != 'B') || (n == 2 && b[1] != '\n'))
		return -1;
	return *b - 'A';
}

static void
write_record(const struct slot *s, const char *leaf, const char *value, int fixed)
{
	char path[MAXPATHLEN], check[70];
	struct stat st;
	size_t n = strlen(value);
	int fd, dir;

	slot_path(path, sizeof(path), s->markers, leaf);
	fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC | (fixed ? 0 : O_CREAT), 0644);
	if (fd == -1 || fstat(fd, &st) == -1)
		err(1, "%s", path);
	if (!S_ISREG(st.st_mode) || (fixed && st.st_size != 1))
		errx(1, "invalid loader record: %s", path);
	if (pwrite(fd, value, n, 0) != (ssize_t)n || (!fixed && ftruncate(fd, n) == -1) ||
	    fsync(fd) == -1 || close(fd) == -1)
		err(1, "%s", path);
	dir = open(s->markers, O_RDONLY | O_DIRECTORY);
	if (dir == -1 || fsync(dir) == -1 || close(dir) == -1)
		err(1, "%s", s->markers);
	if (record(s, leaf, check, sizeof(check)) != (ssize_t)n || memcmp(check, value, n))
		errx(1, "loader record readback failed: %s", path);
}

/* Create or replace a loader record of any length. */
void
slot_record_create(const struct slot *s, const char *leaf, const char *value)
{
	write_record(s, leaf, value, 0);
}

void
slot_marker(const struct slot *s, const char *leaf, int index)
{
	char value[] = "-";
	if (index >= 0)
		*value = 'A' + index;
	write_record(s, leaf, value, 1);
}

/* Clear the loader's count of boots that did not reach a healthy system. */
void
slot_booted(const struct slot *s)
{
	char path[MAXPATHLEN];
	struct stat st;

	if (!s->efi || eu_get(s->profile, "recovery") == NULL)
		return;
	slot_path(path, sizeof(path), s->markers, "attempts.dat");
	/* An installation without the file has no boot limit. */
	if (lstat(path, &st) == -1 && errno == ENOENT)
		return;
	/* Not a fixed record: this also shortens a hand-written "0\n". */
	write_record(s, "attempts.dat", "0", 0);
}

void
slot_receipt(const struct slot *s, int index, const char *sha)
{
	char buf[69] = "-\n";
	if (sha != NULL) {
		if (!slot_hash(sha))
			errx(1, "invalid preparation digest");
		snprintf(buf, sizeof(buf), "%c %s\n", 'A' + index, sha);
	}
	write_record(s, "osplan.dat", buf, 0);
}

void
slot_wedge(const char *path, struct dkwedge_info *w)
{
	char raw[MAXPATHLEN];
	int fd;

	if (getdiskrawname(raw, sizeof(raw), path) == NULL)
		err(1, "raw wedge for %s", path);
	fd = open(raw, O_RDONLY | O_CLOEXEC);
	if (fd == -1 || ioctl(fd, DIOCGWEDGEINFO, w) == -1)
		err(1, "get wedge %s", raw);
	close(fd);
}

static void
shared_directory(const char *path, int optional)
{
	struct stat st;

	if (lstat(path, &st) == -1) {
		if (optional && errno == ENOENT)
			return;
		err(1, "%s", path);
	}
	if (!S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 022))
		errx(1, "unsafe shared data directory: %s", path);
}

const char *
slot_shared_data(const struct eu_json *profile)
{
	const char *paths[] = { "/", "/data", "/usr/pkg", "/home" };
	const char *types[] = { "ffs", "ffs", "null", "null" };
	const struct statvfs *matches[__arraycount(paths)] = { NULL };
	const char *pkg = "/data/pkg", *alt = "/data/pkg.alt";
	const char *label, *active;
	const struct eu_json *roots;
	struct dkwedge_info root, data;
	struct statvfs *mounts;
	int n, i;
	size_t j;

	if (eu_get(profile, "shared_data") == NULL)
		return NULL;
	label = field(profile, "shared_data");
	roots = eu_get(profile, "roots");
	if (roots != NULL && (!strcmp(label, field(roots, "A")) ||
	    !strcmp(label, field(roots, "B"))))
		errx(1, "shared data label must be separate from both roots");

	n = getmntinfo(&mounts, MNT_NOWAIT);
	if (n <= 0)
		err(1, "mount table");
	for (i = 0; i < n; i++) {
		const char *path = mounts[i].f_mntonname;

		for (j = 0; j < __arraycount(paths); j++) {
			if (strcmp(path, paths[j]))
				continue;
			if (matches[j] != NULL || strcmp(mounts[i].f_fstypename,
			    types[j]))
				errx(1, "ambiguous or wrong file system at %s", path);
			matches[j] = &mounts[i];
		}
		if (!strcmp(path, pkg) || !strcmp(path, alt) ||
		    !strcmp(path, "/data/home") ||
		    !strncmp(path, "/data/pkg/", sizeof("/data/pkg/") - 1) ||
		    !strncmp(path, "/data/pkg.alt/", sizeof("/data/pkg.alt/") - 1) ||
		    !strncmp(path, "/usr/pkg/", sizeof("/usr/pkg/") - 1))
			errx(1, "unexpected mount in shared data layout: %s", path);
	}
	for (j = 0; j < __arraycount(paths); j++) {
		if (matches[j] == NULL)
			errx(1, "missing shared data mount: %s", paths[j]);
	}

	slot_wedge(matches[0]->f_mntfromname, &root);
	slot_wedge(matches[1]->f_mntfromname, &data);
	if (strcmp((char *)data.dkw_wname, label) ||
	    strcmp(data.dkw_ptype, DKW_PTYPE_FFS) ||
	    strcmp(data.dkw_parent, root.dkw_parent) ||
	    !strcmp(data.dkw_devname, root.dkw_devname))
		errx(1, "/data must be the configured FFS wedge on the root disk");
	if (strcmp(matches[3]->f_mntfromname, "/data/home"))
		errx(1, "/home must be mounted from /data/home");
	if (!strcmp(matches[2]->f_mntfromname, pkg))
		active = pkg;
	else if (!strcmp(matches[2]->f_mntfromname, alt))
		active = alt;
	else
		errx(1, "/usr/pkg must be mounted from /data/pkg or /data/pkg.alt");

	shared_directory("/", 0);
	shared_directory("/data", 0);
	shared_directory(pkg, active != pkg);
	shared_directory(alt, active != alt);
	shared_directory("/data/home", 0);
	shared_directory("/usr", 0);
	shared_directory("/usr/pkg", 0);
	shared_directory("/home", 0);
	return active;
}

/*
 * Origin: EmberBSD (AI-assisted).
 *
 * The vendor GPT of a U-Boot board can give every partition the Microsoft
 * basic data type, which the kernel reports as NTFS.  The profile names the
 * slot, and the installer looks at the content before it writes there.
 */
static int
slot_type(const struct slot *s, const char *ptype)
{

	return strcmp(ptype, DKW_PTYPE_FFS) == 0 ||
	    (!s->efi && strcmp(ptype, DKW_PTYPE_NTFS) == 0);
}

static void
devices(struct slot *s)
{
	struct dkwedge_info root, esp, all[128], *w;
	struct dkwedge_list wl = {.dkwl_buf = all, .dkwl_bufsize = sizeof(all)};
	struct statvfs rm, em, *mounts;
	struct stat disk, source;
	char path[MAXPATHLEN], raw[MAXPATHLEN];
	int fd, n, i, j, found = 0;
	unsigned k;

	if (statvfs("/", &rm) || statvfs("/boot", &em))
		err(1, "mount table");
	if (strcmp(rm.f_fstypename, "ffs") || strcmp(em.f_fstypename, "msdos") ||
	    strcmp(em.f_mntonname, "/boot"))
		errx(1, "expected FFS root and FAT ESP at /boot");
	slot_wedge(rm.f_mntfromname, &root);
	slot_wedge(em.f_mntfromname, &esp);
	if (strcmp((char *)esp.dkw_wname, s->esp) || strcmp(root.dkw_parent, esp.dkw_parent))
		errx(1, "ESP and root must belong to the configured disk");
	fd = opendisk(root.dkw_parent, O_RDONLY, raw, sizeof(raw), 0);
	if (fd == -1 || ioctl(fd, DIOCLWEDGES, &wl) == -1)
		err(1, "list root disk wedges");
	close(fd);
	if (wl.dkwl_ncopied != wl.dkwl_nwedges)
		errx(1, "incomplete wedge list");
	s->running = -1;
	for (k = 0; k < wl.dkwl_ncopied; k++) {
		w = &all[k];
		if (strcmp((char *)w->dkw_wname, s->esp) == 0)
			found++;
		for (j = 0; j < 2; j++) {
			if (strcmp((char *)w->dkw_wname, s->label[j]))
				continue;
			if (s->device[j][0] || !slot_type(s, w->dkw_ptype))
				errx(1, "ambiguous or non-FFS slot %c", 'A' + j);
			slot_path(s->device[j], sizeof(s->device[j]), "/dev", w->dkw_devname);
			if (!strcmp(w->dkw_devname, root.dkw_devname))
				s->running = j;
		}
	}
	if (found != 1 || s->running < 0 || !s->device[0][0] || !s->device[1][0])
		errx(1, "incomplete A/B disk layout");
	n = getmntinfo(&mounts, MNT_NOWAIT);
	if (n <= 0)
		err(1, "mount table");
	for (j = 0; j < 2; j++) {
		strlcpy(path, s->device[j], sizeof(path));
		if (stat(path, &disk) || !S_ISBLK(disk.st_mode))
			errx(1, "invalid block device: %s", path);
		for (i = 0; i < n; i++) {
			if (!strcmp(path, mounts[i].f_mntfromname) ||
			    (stat(mounts[i].f_mntfromname, &source) == 0 &&
				S_ISBLK(source.st_mode) && source.st_rdev == disk.st_rdev))
				s->mounted[j] = 1;
		}
	}
}

/* Read the FDT chosen property emitted only for a hardware watchdog trial. */
static int
uboot_trial(void)
{
	char line[512];
	FILE *stream = popen("/usr/sbin/ofctl -p /chosen", "r");
	int trial = 0;
	if (stream == NULL)
		err(1, "ofctl");
	while (fgets(line, sizeof(line), stream) != NULL)
		if (strcspn(line, " \t\r\n") == strlen("emberbsd,trial-watchdog") &&
		    strncmp(line, "emberbsd,trial-watchdog", strlen("emberbsd,trial-watchdog")) ==
			0)
			trial = 1;
	if (pclose(stream) != 0)
		errx(1, "cannot read /chosen");
	return trial;
}

static void
read_machine(const char *key, char *value, size_t size)
{
	size_t n = size;
	if (sysctlbyname(key, value, &n, NULL, 0) || !n || value[n - 1] != 0)
		errx(1, "cannot read %s", key);
}

static void
check_machine(const char *key, const char *expected)
{
	char value[256];
	read_machine(key, value, sizeof(value));
	if (strcmp(value, expected))
		errx(1, "hardware profile mismatch: %s", key);
}

/* An installed profile can name one model or a group of models. */
static void
check_models(const struct eu_json *models)
{
	char value[256];
	const char *name = eu_string(models);
	int match = 0;

	if (name != NULL && *name != '\0') {
		check_machine("hw.model", name);
		return;
	}
	if (models == NULL || models->type != EU_ARRAY || models->child == NULL)
		errx(1, "hardware profile mismatch: hw.model");
	read_machine("hw.model", value, sizeof(value));
	for (const struct eu_json *m = models->child; m; m = m->next) {
		name = eu_string(m);
		if (name == NULL || *name == '\0')
			errx(1, "hardware profile mismatch: hw.model");
		if (strcmp(value, name) == 0)
			match = 1;
	}
	if (!match)
		errx(1, "hardware profile mismatch: hw.model");
}

/* Check the model and DMI identity that a hardware profile claims. */
void
slot_check_machine(const struct eu_json *profile)
{
	const struct eu_json *dmi;

	check_models(eu_get(profile, "model"));
	dmi = eu_get(profile, "dmi");
	if (dmi) {
		check_machine("machdep.dmi.system-product", field(dmi, "product"));
		check_machine("machdep.dmi.system-vendor", field(dmi, "vendor"));
	}
}

struct eu_json *
slot_profile_file(const char *path)
{
	struct stat st;
	struct eu_json *profile;
	if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 022))
		errx(1, "unsafe or missing %s", path);
	if ((profile = eu_json_file(path, 64 * 1024)) == NULL)
		err(1, "%s", path);
	return profile;
}

struct eu_json *
slot_profile(void)
{
	return slot_profile_file(PROFILE);
}

void
slot_layout(struct slot *s)
{
	char buf[69], running[2];
	const struct eu_json *roots;
	enum eu_adapter adapter;
	ssize_t n;

	memset(s, 0, sizeof(*s));
	s->profile = slot_profile();
	adapter = eu_profile_adapter(s->profile);
	if (adapter != EU_ADAPTER_UBOOT && adapter != EU_ADAPTER_EFI)
		errx(1, "unsupported slot adapter or storage");
	s->efi = adapter == EU_ADAPTER_EFI;
	slot_check_machine(s->profile);
	roots = eu_get(s->profile, "roots");
	s->label[0] = field(roots, "A");
	s->label[1] = field(roots, "B");
	s->esp = field(s->profile, "esp");
	if (!strcmp(s->label[0], s->label[1]) || !strcmp(s->label[0], s->esp) ||
	    !strcmp(s->label[1], s->esp))
		errx(1, "duplicate profile labels");
	devices(s);
	(void)slot_shared_data(s->profile);
	s->markers = s->efi ? "/boot/EFI/EmberBSD" : "/boot";
	running[0] = 'A' + s->running;
	running[1] = 0;
	s->trial = s->efi ? efi_trial(running) : uboot_trial();
	if (s->trial < 0)
		err(1, "loader does not identify this boot");
	s->good = marker(s, "osgood.dat");
	s->back = marker(s, "osback.dat");
	s->next = marker(s, "osnext.dat");
	s->prepared = -1;
	n = record(s, "osplan.dat", buf, sizeof(buf));
	if (n == 67 && (buf[0] == 'A' || buf[0] == 'B') && buf[1] == ' ' && buf[66] == '\n') {
		buf[66] = 0;
		if (slot_hash(buf + 2)) {
			s->prepared = buf[0] - 'A';
			strlcpy(s->digest, buf + 2, sizeof(s->digest));
		}
	}
}

void
slot_inactive(struct slot *s, int dest)
{
	int confirmed = s->good >= 0 ? s->good : s->back;
	if (s->efi && !efi_reset_capable(field(s->profile, "reset_provider")))
		errx(1, "firmware has no matching watchdog handoff for trial boots");
	if (s->running != confirmed || s->running == dest || s->mounted[dest] || s->next >= 0 ||
	    (s->trial && s->good != s->running))
		errx(1, "operation needs a confirmed root and an unmounted inactive slot");
}

void
slot_arm(struct slot *s, int dest)
{
	int confirmed = s->good >= 0 ? s->good : s->back;

	slot_inactive(s, dest);
	if (s->prepared != dest || s->good != confirmed || s->back != confirmed)
		errx(1, "incomplete slot preparation");
	slot_marker(s, "osnext.dat", dest);
}

void
slot_begin_prepare(const struct slot *s, int dest)
{
	if (s->good != s->running)
		slot_marker(s, "osgood.dat", s->running);
	if (s->back != s->running)
		slot_marker(s, "osback.dat", s->running);
	slot_receipt(s, dest, NULL);
}
