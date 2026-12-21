/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Move a running single-root EFI system to the A/B slot layout.
 *
 * The running root becomes slot A and stays unchanged, except that it gets
 * a kernel file where the loader looks for one.  A new GPT partition becomes
 * slot B.  B takes the signed sets, the local settings and one trial boot.
 * Nothing restarts the machine.
 */
#include <sys/param.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sha2.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <util.h>

#include "adopt_check.h"
#include "install.h"
#include "profile.h"

#define STAGE "/usr/libexec/ember-stage-adopt"
#define WORK_PREFIX "/var/tmp/ember-adopt."
#define PROFILE_PATH "/etc/ember-update-profile.json"
#define ENTRY_LABEL "EmberBSD A/B"
#define MAX_ARGS 8
#define MAX_FILE (16 * 1024 * 1024)

struct adopt {
	struct slot s;
	struct input in;
	const char *directory, *profile_path, *health, *carry, *kernel, *size;
	const char *args[MAX_ARGS];
	size_t nargs;
	bool force, check_only;
	const char *arch, *loader, *provider;
	char disk[32], esp_dev[32], b_dev[32];
	char work[MAXPATHLEN], esp_dir[MAXPATHLEN], b_dir[MAXPATHLEN], markers[MAXPATHLEN];
	bool esp_mounted, b_mounted;
	int a_index, b_index, esp_index;
	uint64_t a_sectors, b_sectors;
	unsigned secsize;
	unsigned char *loader_data;
	size_t loader_size;
};

static struct adopt *cleanup_state;

static __dead void
usage(void)
{
	errx(1, "usage: ember-install-slot adopt [-fn] [-s SIZE] [-b ARG] [-c CARRY] "
	    "[-k KERNEL] -H HEALTH DIRECTORY PROFILE");
}

static void
umount_dir(const char *dir, bool *flag)
{
	if (*flag) {
		if (unmount(dir, 0) != 0)
			warn("unmount %s", dir);
		else
			*flag = false;
	}
}

static void
cleanup(void)
{
	struct adopt *a = cleanup_state;

	if (a == NULL)
		return;
	umount_dir(a->b_dir, &a->b_mounted);
	umount_dir(a->esp_dir, &a->esp_mounted);
	if (a->work[0] && !a->b_mounted && !a->esp_mounted) {
		pid_t pid;

		/* The mount points are empty now; rm cannot cross into a file system. */
		if (rmdir(a->b_dir) && errno != ENOENT)
			warn("%s", a->b_dir);
		if (rmdir(a->esp_dir) && errno != ENOENT)
			warn("%s", a->esp_dir);
		pid = fork();
		if (pid == 0) {
			execl("/bin/rm", "rm", "-rf", a->work, (char *)NULL);
			_exit(127);
		}
		if (pid > 0)
			(void)waitpid(pid, NULL, 0);
	}
}

/* Run a program and return its standard output without the final newline. */
static void
capture(char *out, size_t cap, const char *program, ...)
{
	va_list ap;
	const char *argv[24];
	size_t n = 0, used = 0;
	int p[2], status;
	pid_t pid;
	ssize_t r;

	argv[n++] = program;
	va_start(ap, program);
	while ((argv[n] = va_arg(ap, const char *)) != NULL && n < __arraycount(argv) - 1)
		n++;
	va_end(ap);
	if (pipe(p) != 0)
		err(1, "pipe");
	pid = fork();
	if (pid < 0)
		err(1, "fork");
	if (pid == 0) {
		close(p[0]);
		if (dup2(p[1], STDOUT_FILENO) < 0)
			_exit(126);
		close(p[1]);
		execv(program, __UNCONST(argv));
		warn("%s", program);
		_exit(127);
	}
	close(p[1]);
	while ((r = read(p[0], out + used, cap - 1 - used)) > 0 || (r < 0 && errno == EINTR)) {
		if (r > 0)
			used += (size_t)r;
		if (used == cap - 1)
			break;
	}
	close(p[0]);
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			err(1, "waitpid");
	out[used] = '\0';
	out[strcspn(out, "\n")] = '\0';
	if (!WIFEXITED(status) || WEXITSTATUS(status))
		errx(1, "%s failed", program);
}

static unsigned char *
read_all(const char *path, size_t *size)
{
	struct stat st;
	unsigned char *data;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 1 ||
	    st.st_size > MAX_FILE)
		err(1, "%s", path);
	if ((data = malloc((size_t)st.st_size)) == NULL ||
	    read(fd, data, (size_t)st.st_size) != st.st_size)
		err(1, "%s", path);
	close(fd);
	*size = (size_t)st.st_size;
	return data;
}

/* A root-owned regular input that no other user can write. */
static void
trusted_file(const char *path, off_t limit)
{
	struct stat st;

	if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_uid ||
	    (st.st_mode & 022) || st.st_size < 1 || st.st_size > limit)
		errx(1, "unsafe or missing input: %s", path);
}

static void
check_health(const char *path)
{
	char head[2];
	int fd;

	trusted_file(path, 64 * 1024);
	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || read(fd, head, 2) != 2 || head[0] != '#' || head[1] != '!')
		errx(1, "the health check must be a script: %s", path);
	close(fd);
}

static void
check_carry(const char *path)
{
	FILE *f;
	char *line = NULL, *tok;
	size_t cap = 0;
	int count = 0;

	trusted_file(path, 64 * 1024);
	if ((f = fopen(path, "r")) == NULL)
		err(1, "%s", path);
	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "#")] = '\0';
		for (tok = strtok(line, " \t\r\n"); tok; tok = strtok(NULL, " \t\r\n")) {
			if (!adopt_path_ok(tok) || adopt_path_reserved(tok))
				errx(1, "invalid carry entry: %s", tok);
			if (++count > 4096)
				errx(1, "too many carry entries");
		}
	}
	if (ferror(f) || fclose(f))
		err(1, "%s", path);
	free(line);
}

static void
check_profile(struct adopt *a)
{
	const struct eu_json *p = a->s.profile, *roots = eu_get(p, "roots"),
	    *target = eu_get(p, "target");
	const char *l;

	if (eu_get(p, "slots") != NULL)
		errx(1, "expected the installed profile (the \"slots\" object), not the "
		    "image description");
	if (eu_profile_adapter(p) != EU_ADAPTER_EFI)
		errx(1, "adoption needs an efiboot profile on FFS");
	if (eu_get(p, "shared_data") != NULL || eu_get(p, "recovery") != NULL)
		errx(1, "adoption does not support shared_data or recovery profiles");
	if (roots == NULL || !adopt_label_ok(l = field(roots, "A")) ||
	    !adopt_label_ok(field(roots, "B")) || !adopt_label_ok(field(p, "esp")))
		errx(1, "invalid partition labels in the profile");
	a->s.label[0] = field(roots, "A");
	a->s.label[1] = field(roots, "B");
	a->s.esp = field(p, "esp");
	if (!strcmp(a->s.label[0], a->s.label[1]) || !strcmp(a->s.label[0], a->s.esp) ||
	    !strcmp(a->s.label[1], a->s.esp))
		errx(1, "duplicate profile labels");
	a->provider = field(p, "reset_provider");
	if (!adopt_provider_ok(a->provider))
		errx(1, "invalid reset provider in the profile");
	if (target == NULL || (a->arch = eu_string(eu_get(target, "arch"))) == NULL ||
	    (a->loader = adopt_loader_name(a->arch)) == NULL)
		errx(1, "unsupported target architecture");
	for (size_t i = 0; i < a->nargs; i++)
		if (!adopt_arg_ok(a->arch, a->args[i]))
			errx(1, "invalid loader argument: %s", a->args[i]);
}

static bool
device_mounted(const char *devname)
{
	struct statvfs *mounts;
	struct stat disk, source;
	char path[MAXPATHLEN];
	int n = getmntinfo(&mounts, MNT_NOWAIT);

	snprintf(path, sizeof(path), "/dev/%s", devname);
	if (n <= 0)
		err(1, "mount table");
	if (stat(path, &disk) || !S_ISBLK(disk.st_mode))
		errx(1, "invalid block device: %s", path);
	for (int i = 0; i < n; i++)
		if (!strcmp(path, mounts[i].f_mntfromname) ||
		    (stat(mounts[i].f_mntfromname, &source) == 0 && S_ISBLK(source.st_mode) &&
			source.st_rdev == disk.st_rdev))
			return true;
	return false;
}

/* The fstab must not name slot B: a mount there would hide an in-use partition. */
static void
check_fstab(const struct adopt *a)
{
	FILE *f = fopen("/etc/fstab", "r");
	char *line = NULL, name[64], dev[64];
	size_t cap = 0;

	snprintf(name, sizeof(name), "NAME=%s", a->s.label[1]);
	snprintf(dev, sizeof(dev), "/dev/%s", a->b_dev);
	if (f == NULL)
		return;
	while (getline(&line, &cap, f) >= 0) {
		char *save, *src;
		line[strcspn(line, "#")] = '\0';
		src = strtok_r(line, " \t\r\n", &save);
		if (src && (!strcmp(src, name) || (a->b_dev[0] && !strcmp(src, dev))))
			errx(1, "/etc/fstab names the new slot B (%s)", src);
	}
	fclose(f);
	free(line);
}

static void
layout(struct adopt *a)
{
	struct dkwedge_info root, all[128], *w;
	struct dkwedge_list wl = {.dkwl_buf = all, .dkwl_bufsize = sizeof(all)};
	struct statvfs rm;
	char raw[MAXPATHLEN];
	int fd, esp_found = 0;
	unsigned k;

	if (statvfs("/", &rm) || strcmp(rm.f_fstypename, "ffs"))
		errx(1, "the running root is not FFS");
	slot_wedge(rm.f_mntfromname, &root);
	if (strcmp((char *)root.dkw_wname, a->s.label[0]))
		errx(1, "the running root is labelled %s, the profile names %s for slot A",
		    (char *)root.dkw_wname, a->s.label[0]);
	if (strcmp(root.dkw_ptype, DKW_PTYPE_FFS))
		errx(1, "the running root wedge is not FFS");
	strlcpy(a->disk, root.dkw_parent, sizeof(a->disk));
	a->a_sectors = root.dkw_size;
	fd = opendisk(a->disk, O_RDONLY, raw, sizeof(raw), 0);
	if (fd == -1 || ioctl(fd, DIOCLWEDGES, &wl) == -1 ||
	    ioctl(fd, DIOCGSECTORSIZE, &a->secsize) == -1)
		err(1, "list wedges of %s", a->disk);
	close(fd);
	if (wl.dkwl_ncopied != wl.dkwl_nwedges)
		errx(1, "incomplete wedge list");
	a->b_dev[0] = '\0';
	for (k = 0; k < wl.dkwl_ncopied; k++) {
		w = &all[k];
		if (!strcmp((char *)w->dkw_wname, a->s.esp)) {
			if (esp_found++ || strcmp(w->dkw_ptype, DKW_PTYPE_FAT))
				errx(1, "the ESP %s is ambiguous or not FAT", a->s.esp);
			strlcpy(a->esp_dev, w->dkw_devname, sizeof(a->esp_dev));
		}
		if (!strcmp((char *)w->dkw_wname, a->s.label[0]) &&
		    strcmp(w->dkw_devname, root.dkw_devname))
			errx(1, "label %s names a second partition", a->s.label[0]);
		if (!strcmp((char *)w->dkw_wname, a->s.label[1])) {
			if (a->b_dev[0] || strcmp(w->dkw_ptype, DKW_PTYPE_FFS))
				errx(1, "slot B label is ambiguous or not FFS");
			strlcpy(a->b_dev, w->dkw_devname, sizeof(a->b_dev));
			a->b_sectors = w->dkw_size;
		}
	}
	if (esp_found != 1)
		errx(1, "no ESP wedge labelled %s on %s", a->s.esp, a->disk);
	if (device_mounted(a->esp_dev))
		errx(1, "the ESP is mounted; unmount it, adoption mounts it itself");
	if (a->b_dev[0]) {
		if (!a->force)
			errx(1, "slot B (%s) exists; use -f to reuse an unused partition",
			    a->s.label[1]);
		if (!strcmp(a->b_dev, root.dkw_devname) || !strcmp(a->b_dev, a->esp_dev) ||
		    device_mounted(a->b_dev))
			errx(1, "slot B (%s) is in use", a->b_dev);
	}
	check_fstab(a);
}

static uint64_t
parse_size(const struct adopt *a)
{
	char *end;
	unsigned long long v;
	uint64_t bytes;

	if (a->size == NULL)
		return a->a_sectors;
	errno = 0;
	v = strtoull(a->size, &end, 10);
	if (errno || end == a->size || v == 0)
		errx(1, "invalid size: %s", a->size);
	switch (*end) {
	case '\0':
		return v;
	case 'm': case 'M':
		bytes = (uint64_t)v << 20;
		break;
	case 'g': case 'G':
		bytes = (uint64_t)v << 30;
		break;
	default:
		errx(1, "invalid size: %s", a->size);
	}
	if (end[1] != '\0' || bytes / a->secsize == 0)
		errx(1, "invalid size: %s", a->size);
	return bytes / a->secsize;
}

static void
check_state(const struct adopt *a)
{
	struct stat st;
	struct eu_json *old;

	/* An installed A/B or unrecognized profile is not a single-root system. */
	if (lstat(PROFILE_PATH, &st) == 0) {
		if (!S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 022))
			errx(1, "unsafe " PROFILE_PATH);
		if ((old = eu_json_file(PROFILE_PATH, 64 * 1024)) == NULL ||
		    eu_profile_adapter(old) != EU_ADAPTER_SINGLE)
			errx(1, "this system already has an A/B or unknown profile");
		eu_json_free(old);
	} else if (errno != ENOENT)
		err(1, PROFILE_PATH);
	if (lstat("/var/db/ember-update/installed.json", &st) == 0 &&
	    lstat("/var/db/ember-update/attempt.json", &st) == 0)
		errx(1, "an update attempt is recorded; finish it first");
}

/* Read the kernel for slot A: the loader opens /netbsd on that root. */
static void
check_a_kernel(const struct adopt *a)
{
	unsigned char head[20];
	struct stat st;
	int fd;

	if (lstat("/netbsd", &st) == 0) {
		fd = open("/netbsd", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0 || !S_ISREG(st.st_mode) || read(fd, head, sizeof(head)) != sizeof(head) ||
		    memcmp(head, "\177ELF", 4))
			errx(1, "/netbsd is not a kernel file");
		close(fd);
		return;
	}
	if (errno != ENOENT)
		err(1, "/netbsd");
	if (a->kernel == NULL)
		errx(1, "/netbsd is missing; give the running kernel with -k");
	trusted_file(a->kernel, 256 * 1024 * 1024);
	fd = open(a->kernel, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || read(fd, head, sizeof(head)) != sizeof(head) || memcmp(head, "\177ELF", 4))
		errx(1, "not a kernel file: %s", a->kernel);
	close(fd);
}

static void
extract_boot(struct adopt *a)
{
	char boot[MAXPATHLEN], archive[MAXPATHLEN], loader[MAXPATHLEN], member[64];
	const char *tag;

	slot_path(boot, sizeof(boot), a->work, "boot");
	if (mkdir(boot, 0700))
		err(1, "%s", boot);
	slot_path(archive, sizeof(archive), a->directory, "boot.tar.xz");
	snprintf(member, sizeof(member), "./%s", a->loader);
	install_run("/bin/tar", "-xpf", archive, "-C", boot, "./netbsd", member, NULL);
	tag = field(a->s.profile, "kernel");
	install_check_kernel(boot, "netbsd", a->in.commit, tag, 0);
	slot_path(loader, sizeof(loader), boot, a->loader);
	a->loader_data = read_all(loader, &a->loader_size);
	if (!adopt_efi_ok(a->loader_data, a->loader_size, a->arch))
		errx(1, "the boot set has no production EFI loader for %s", a->arch);
}

static void
esp_mount(struct adopt *a, bool readonly)
{
	char dev[MAXPATHLEN];

	snprintf(dev, sizeof(dev), "/dev/%s", a->esp_dev);
	if (readonly)
		install_run("/sbin/mount_msdos", "-l", "-o", "rdonly", dev, a->esp_dir, NULL);
	else
		install_run("/sbin/mount_msdos", "-l", dev, a->esp_dir, NULL);
	a->esp_mounted = true;
}

/* Read a record from the ESP directory. Return -1 if it does not exist. */
static ssize_t
esp_read(const struct adopt *a, const char *leaf, unsigned char *buf, size_t cap)
{
	char path[MAXPATHLEN];
	struct stat st;
	int fd;
	ssize_t n;

	slot_path(path, sizeof(path), a->markers, leaf);
	if (lstat(path, &st) == -1 && errno == ENOENT)
		return -1;
	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || (size_t)st.st_size > cap ||
	    (n = read(fd, buf, cap)) != st.st_size)
		errx(1, "unusable ESP file: %s", path);
	close(fd);
	return n;
}

/*
 * Old files stay. A file that this adoption writes must not exist, or must
 * already hold the same bytes.
 */
static bool
esp_same(const struct adopt *a, const char *leaf, const void *data, size_t len)
{
	unsigned char *buf = malloc(len + 1);
	ssize_t n;
	bool same;

	if (buf == NULL)
		err(1, "malloc");
	n = esp_read(a, leaf, buf, len + 1);
	if (n < 0) {
		free(buf);
		return false;
	}
	same = (size_t)n == len && !memcmp(buf, data, len);
	free(buf);
	if (!same)
		errx(1, "%s/%s differs from the file that adoption writes; "
		    "remove it by hand if it is obsolete", a->markers, leaf);
	return true;
}

static void
esp_put(const struct adopt *a, const char *leaf, const void *data, size_t len)
{
	char path[MAXPATHLEN], tmp[MAXPATHLEN];
	int fd, dir;

	if (esp_same(a, leaf, data, len))
		return;
	slot_path(path, sizeof(path), a->markers, leaf);
	slot_path(tmp, sizeof(tmp), a->markers, ".adopt.tmp");
	(void)unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, data, len) != (ssize_t)len || fsync(fd) || close(fd) ||
	    rename(tmp, path))
		err(1, "write %s", path);
	dir = open(a->markers, O_RDONLY | O_DIRECTORY);
	if (dir < 0 || fsync(dir) || close(dir))
		err(1, "%s", a->markers);
	if (!esp_same(a, leaf, data, len))
		errx(1, "readback failed: %s", path);
}

static const char *const enrolled[] = {
	"osgood.dat", "osback.dat", "osnext.dat", "osplan.dat"
};

/* Make the EFI directory, or refuse an ESP that already has slot state. */
static void
esp_inspect(struct adopt *a)
{
	char path[MAXPATHLEN];
	struct stat st;
	unsigned char b[2];

	slot_path(a->markers, sizeof(a->markers), a->esp_dir, "EFI/EmberBSD");
	slot_path(path, sizeof(path), a->esp_dir, "EFI");
	if (lstat(path, &st) == 0 && !S_ISDIR(st.st_mode))
		errx(1, "unexpected ESP entry: %s", path);
	if (lstat(a->markers, &st) == 0) {
		if (!S_ISDIR(st.st_mode))
			errx(1, "unexpected ESP entry: %s", a->markers);
		for (size_t i = 0; i < __arraycount(enrolled); i++)
			if (esp_read(a, enrolled[i], b, sizeof(b)) >= 0)
				errx(1, "the ESP already holds slot state (%s)", enrolled[i]);
	}
}

static void
esp_directory(const struct adopt *a)
{
	char path[MAXPATHLEN];

	slot_path(path, sizeof(path), a->esp_dir, "EFI");
	if (mkdir(path, 0755) && errno != EEXIST)
		err(1, "%s", path);
	if (mkdir(a->markers, 0755) && errno != EEXIST)
		err(1, "%s", a->markers);
}

static void
build_configs(struct adopt *a, char menu[2][1024])
{
	for (int i = 0; i < 2; i++)
		if (adopt_menu(menu[i], 1024, 'A' + i, i ? a->b_index : a->a_index,
		    a->s.label[i], a->arch, a->args, a->nargs) < 0)
			errx(1, "cannot format the loader menu for slot %c", 'A' + i);
}

static void
index_of(struct adopt *a, const char *label, int *out)
{
	char text[32];
	char *end;
	long v;

	capture(text, sizeof(text), STAGE, "index", a->disk, label, NULL);
	v = strtol(text, &end, 10);
	if (*end != '\0' || v < 1 || v > 16)
		errx(1, "GPT index of %s is %s, expected 1 to 16", label, text);
	*out = (int)v;
}

static void
make_dirs(struct adopt *a)
{
	char template[] = WORK_PREFIX "XXXXXXXX";
	struct stat parent, root;
	char canonical[MAXPATHLEN];

	if (!realpath("/var/tmp", canonical) || strcmp(canonical, "/var/tmp") ||
	    stat(canonical, &parent) || !S_ISDIR(parent.st_mode) || parent.st_uid ||
	    ((parent.st_mode & 022) && !(parent.st_mode & S_ISVTX)) || stat("/", &root) ||
	    parent.st_dev != root.st_dev)
		errx(1, "expected a protected /var/tmp on the active root");
	if (!mkdtemp(template))
		err(1, "create work directory");
	strlcpy(a->work, template, sizeof(a->work));
	slot_path(a->b_dir, sizeof(a->b_dir), a->work, "root");
	slot_path(a->esp_dir, sizeof(a->esp_dir), a->work, "esp");
	if (mkdir(a->b_dir, 0700) || mkdir(a->esp_dir, 0700))
		err(1, "create mount points");
}

static void
report(const struct adopt *a, const char *what)
{
	printf("adopt: %s: root %s on %s, slot B %s, ESP %s\n", what, a->s.label[0], a->disk,
	    a->b_dev[0] ? a->b_dev : "to be created", a->esp_dev);
	fflush(stdout);
}

/* The sets must exist and fit; return the sum of their archive sizes. */
static uint64_t
archive_bytes(const struct adopt *a)
{
	static const char *const sets[] = {"boot", "base", "etc", "comp"};
	uint64_t sum = 0;

	for (size_t i = 0; i < __arraycount(sets); i++) {
		char leaf[MAXPATHLEN];
		struct stat st;

		snprintf(leaf, sizeof(leaf), "%s/%s.tar.xz", a->directory, sets[i]);
		if (stat(leaf, &st) == 0)
			sum += (uint64_t)st.st_size;
	}
	return sum;
}

/* Everything that only reads: identity, layout, inputs and the ESP state. */
static void
validate(struct adopt *a, uint64_t *sectors)
{
	char dir[MAXPATHLEN];
	uint64_t want, sum;

	a->s.profile = slot_profile_file(a->profile_path);
	a->s.efi = 1;
	check_profile(a);
	slot_check_machine(a->s.profile);
	check_health(a->health);
	if (a->carry)
		check_carry(a->carry);
	check_state(a);
	layout(a);
	check_a_kernel(a);
	if (!realpath(a->directory, dir) || (a->directory = strdup(dir)) == NULL)
		err(1, "%s", a->directory);
	/* The layout stands for the state after adoption: A confirmed, nothing armed. */
	a->s.good = a->s.back = 0;
	a->s.next = a->s.prepared = -1;
	install_load_input(&a->in, &a->s, "prepare", a->directory);
	if (!a->in.os)
		errx(1, "adoption needs an OS update, not a package plan");
	want = a->b_dev[0] ? a->b_sectors : parse_size(a);
	sum = archive_bytes(a);
	if (want * a->secsize < sum * 6)
		errx(1, "slot B is too small for the sets (%" PRIu64 " bytes of archives)", sum);
	make_dirs(a);
	extract_boot(a);
	esp_mount(a, true);
	esp_inspect(a);
	umount_dir(a->esp_dir, &a->esp_mounted);
	if (!a->b_dev[0]) {
		char text[24];

		snprintf(text, sizeof(text), "%" PRIu64, want);
		install_run(STAGE, "free", a->disk, text, NULL);
	}
	index_of(a, a->s.label[0], &a->a_index);
	index_of(a, a->s.esp, &a->esp_index);
	*sectors = want;
}

/* Create, format and fill slot B. Slot A stays untouched. */
static void
build_b(struct adopt *a, uint64_t sectors)
{
	char text[64], block[MAXPATHLEN], raw[MAXPATHLEN], populate[MAXPATHLEN];

	if (!a->b_dev[0]) {
		char size[24];

		snprintf(size, sizeof(size), "%" PRIu64, sectors);
		capture(text, sizeof(text), STAGE, "slot", a->disk, a->s.label[1], size, NULL);
		if (sscanf(text, "%31s %d", a->b_dev, &a->b_index) != 2 || a->b_index < 1 ||
		    a->b_index > 16)
			errx(1, "unexpected answer for the new slot: %s", text);
	} else
		index_of(a, a->s.label[1], &a->b_index);
	if (a->b_index == a->a_index || a->b_index == a->esp_index || device_mounted(a->b_dev))
		errx(1, "slot B (%s) is not a separate unused partition", a->b_dev);
	snprintf(block, sizeof(block), "/dev/%s", a->b_dev);
	snprintf(raw, sizeof(raw), "/dev/r%s", a->b_dev);
	slot_path(populate, sizeof(populate), a->work, "populate");
	if (mkdir(populate, 0700))
		err(1, "%s", populate);
	install_run("/sbin/newfs", "-O", "2", raw, NULL);
	install_run("/sbin/mount_ffs", block, a->b_dir, NULL);
	a->b_mounted = true;
	install_run(STAGE, "tree", a->b_dir, a->directory, a->profile_path, a->health,
	    a->carry ? a->carry : "", a->s.esp, a->s.label[1], NULL);
	install_adopt_populate(&a->s, &a->in, a->b_dir, populate);
	umount_dir(a->b_dir, &a->b_mounted);
	if (a->b_mounted)
		errx(1, "cannot unmount slot B");
	install_run("/sbin/fsck_ffs", "-fn", raw, NULL);
}

/* Enrol the ESP, arm one trial of B and select it for the next boot. */
static void
enrol(struct adopt *a)
{
	char menu[2][1024], loader[MAXPATHLEN], number[16];
	struct stat st;

	build_configs(a, menu);
	esp_mount(a, false);
	esp_inspect(a);
	/* The loader opens /netbsd on each root before any record names slot A. */
	if (lstat("/netbsd", &st) && errno == ENOENT)
		install_file(a->kernel, "/netbsd", 0555, INSTALL_ATOMIC);
	esp_directory(a);
	a->s.markers = a->markers;
	esp_put(a, a->loader, a->loader_data, a->loader_size);
	esp_put(a, "reset-provider", a->provider, strlen(a->provider));
	esp_put(a, "boot-a.cfg", menu[0], strlen(menu[0]));
	esp_put(a, "boot-b.cfg", menu[1], strlen(menu[1]));
	/* From here the loader treats the ESP as enrolled, with A confirmed. */
	slot_record_create(&a->s, "osgood.dat", "A");
	slot_record_create(&a->s, "osback.dat", "A");
	slot_record_create(&a->s, "osnext.dat", "-");
	slot_receipt(&a->s, 1, a->in.digest);
	snprintf(loader, sizeof(loader), "\\EFI\\EmberBSD\\%s", a->loader);
	{
		char entry[64];
		char esp_index[16];

		snprintf(esp_index, sizeof(esp_index), "%d", a->esp_index);
		capture(entry, sizeof(entry), STAGE, "entry", a->disk, esp_index, loader,
		    ENTRY_LABEL, NULL);
		snprintf(number, sizeof(number), "%s", entry);
	}
	slot_marker(&a->s, "osnext.dat", 1);
	{
		const char *next[] = {STAGE, "next", number, NULL};
		int status;
		pid_t pid = fork();

		if (pid < 0)
			err(1, "fork");
		if (pid == 0) {
			execv(next[0], __UNCONST(next));
			_exit(127);
		}
		while (waitpid(pid, &status, 0) < 0)
			if (errno != EINTR)
				err(1, "waitpid");
		if (!WIFEXITED(status) || WEXITSTATUS(status)) {
			slot_marker(&a->s, "osnext.dat", -1);
			errx(1, "cannot select the trial boot; the trial is disarmed");
		}
	}
	umount_dir(a->esp_dir, &a->esp_mounted);
}

int
install_adopt(int argc, char **argv)
{
	struct adopt a;
	uint64_t sectors;
	int ch;

	memset(&a, 0, sizeof(a));
	optreset = optind = 1;
	while ((ch = getopt(argc, argv, "b:c:fH:k:ns:")) != -1) {
		switch (ch) {
		case 'b':
			if (a.nargs == MAX_ARGS)
				errx(1, "too many -b arguments");
			a.args[a.nargs++] = optarg;
			break;
		case 'c': a.carry = optarg; break;
		case 'f': a.force = true; break;
		case 'H': a.health = optarg; break;
		case 'k': a.kernel = optarg; break;
		case 'n': a.check_only = true; break;
		case 's': a.size = optarg; break;
		default: usage();
		}
	}
	if (argc - optind != 2 || a.health == NULL)
		usage();
	if (geteuid() != 0)
		errx(1, "adoption requires root");
	a.directory = argv[optind];
	a.profile_path = argv[optind + 1];
	cleanup_state = &a;
	atexit(cleanup);
	slot_lock();
	validate(&a, &sectors);
	report(&a, a.check_only ? "checks passed" : "preparing slot B");
	if (a.check_only)
		return 0;
	build_b(&a, sectors);
	enrol(&a);
	report(&a, "slot B is armed for one trial boot; restart to start it");
	return 0;
}
