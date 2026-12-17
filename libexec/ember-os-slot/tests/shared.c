/* SPDX-License-Identifier: BSD-2-Clause */
/* Test model, mount and wedge checks without live hardware. */
#include <sys/param.h>
#include <sys/disk.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <util.h>

static struct statvfs mounts[6];
static const char *scenario;

static void
add_mount(size_t i, const char *target, const char *source, const char *type)
{
	strlcpy(mounts[i].f_mntonname, target, sizeof(mounts[i].f_mntonname));
	strlcpy(mounts[i].f_mntfromname, source, sizeof(mounts[i].f_mntfromname));
	strlcpy(mounts[i].f_fstypename, type, sizeof(mounts[i].f_fstypename));
}

static int
fixture_mounts(struct statvfs **table, int flags)
{
	(void)flags;
	*table = mounts;
	return mounts[5].f_mntonname[0] ? 6 : 5;
}

static int
fixture_lstat(const char *path, struct stat *st)
{
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IFDIR | 0755;
	if (!strcmp(path, "/data/home") && !strcmp(scenario, "symlink"))
		st->st_mode = S_IFLNK | 0777;
	if (!strcmp(path, "/usr") && !strcmp(scenario, "writable"))
		st->st_mode |= S_IWGRP;
	if (!strcmp(path, "/data/pkg.alt") && !strcmp(scenario, "primary")) {
		errno = ENOENT;
		return -1;
	}
	return 0;
}

static const char *
fixture_rawname(char *raw, size_t size, const char *path)
{
	if (strlcpy(raw, path, size) >= size)
		return NULL;
	return raw;
}

static int
fixture_open(const char *path, int flags, ...)
{
	(void)flags;
	return !strcmp(path, "/dev/dk3") ? 3 : 1;
}

static int
fixture_close(int fd)
{
	(void)fd;
	return 0;
}

static int
fixture_ioctl(int fd, unsigned long req, ...)
{
	struct dkwedge_info *w;
	va_list ap;

	if (req != DIOCGWEDGEINFO)
		return -1;
	va_start(ap, req);
	w = va_arg(ap, struct dkwedge_info *);
	va_end(ap);
	memset(w, 0, sizeof(*w));
	strlcpy(w->dkw_devname, fd == 3 ? "dk3" : "dk1",
	    sizeof(w->dkw_devname));
	strlcpy((char *)w->dkw_wname, fd == 3 ? "shared" : "root",
	    sizeof(w->dkw_wname));
	strlcpy(w->dkw_parent, fd == 3 && !strcmp(scenario, "disk") ?
	    "wd1" : "wd0", sizeof(w->dkw_parent));
	strlcpy(w->dkw_ptype, DKW_PTYPE_FFS, sizeof(w->dkw_ptype));
	return 0;
}

static int
fixture_sysctlbyname(const char *name, void *value, size_t *size,
    const void *newval, size_t newlen)
{
	static const char model[] = "Test machine";

	if (strcmp(name, "hw.model") != 0 || newval != NULL || newlen != 0 ||
	    *size < sizeof(model))
		return -1;
	memcpy(value, model, sizeof(model));
	*size = sizeof(model);
	return 0;
}

#define sysctlbyname fixture_sysctlbyname
#define getmntinfo fixture_mounts
#define getdiskrawname fixture_rawname
#define ioctl fixture_ioctl
#define open fixture_open
#define close fixture_close
#define lstat fixture_lstat
#include "../layout.c"

int
main(int argc, char **argv)
{
	char profile[96];

	if (argc == 3 && !strcmp(argv[1], "model")) {
		struct eu_json *obj = eu_json_parse(argv[2], strlen(argv[2]));
		if (obj == NULL)
			return 2;
		check_models(eu_get(obj, "model"));
		eu_json_free(obj);
		return 0;
	}
	if (argc != 2)
		return 2;
	scenario = argv[1];
	if (!strcmp(scenario, "disabled")) {
		const struct eu_json empty = { .type = EU_OBJECT };
		return slot_shared_data(&empty) != NULL;
	}

	snprintf(profile, sizeof(profile),
	    "{\"shared_data\":\"%s\",\"roots\":{\"A\":\"root\",\"B\":\"spare\"}}",
	    !strcmp(scenario, "label") ? "other" : "shared");
	struct eu_json *json = eu_json_parse(profile, strlen(profile));
	if (json == NULL)
		return 2;

	add_mount(0, "/", "/dev/dk1", "ffs");
	add_mount(1, "/data", "/dev/dk3", "ffs");
	add_mount(2, "/usr/pkg", "/data/pkg", "null");
	add_mount(3, "/home", "/data/home", "null");
	add_mount(4, "/var/run/ember-slot.test/root/usr/pkg", "/data/pkg.alt",
	    "null");
	if (!strcmp(scenario, "alternate"))
		add_mount(2, "/usr/pkg", "/data/pkg.alt", "null");
	if (!strcmp(scenario, "duplicate"))
		mounts[5] = mounts[2];
	if (!strcmp(scenario, "missing"))
		mounts[3] = mounts[4];
	if (!strcmp(scenario, "submount"))
		add_mount(5, "/usr/pkg/test", "/elsewhere", "null");
	if (!strcmp(scenario, "lower-submount"))
		add_mount(5, "/data/pkg/test", "/elsewhere", "null");
	if (!strcmp(scenario, "home"))
		add_mount(3, "/home", "/data/other", "null");
	if (!strcmp(scenario, "source"))
		add_mount(2, "/usr/pkg", "/data/other", "null");
	if (!strcmp(scenario, "type"))
		add_mount(2, "/usr/pkg", "/data/pkg", "ffs");
	if (!strcmp(scenario, "root"))
		add_mount(1, "/data", "/dev/dk1", "ffs");

	const char *active = slot_shared_data(json);
	eu_json_free(json);
	if (active == NULL)
		return 2;
	puts(active);
	return 0;
}
