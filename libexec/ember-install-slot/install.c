/* SPDX-License-Identifier: BSD-2-Clause */
/* Populate only the inactive FFS root. The controller owns the signed plan. */
#include <sys/param.h>
#include <sys/extattr.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <dirent.h>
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

#include "install.h"
#include "transition.h"

#define DB "var/db/ember-update"
#define PLAN "emberbsd.install-plan.v1"
#define LOCAL "emberbsd.local-kernel.v1"
#define STAGE_PARENT "/var/tmp"
#define STAGE_PREFIX STAGE_PARENT "/ember-slot."
#ifndef EMBER_LIBEXECDIR
#define EMBER_LIBEXECDIR "/usr/libexec"
#endif
#define SELF EMBER_LIBEXECDIR "/ember-install-slot"
#define STAGE_FFS EMBER_LIBEXECDIR "/ember-stage-ffs"
#define ROOTDB "/usr/pkg/pkgdb"
/* The second kernel of a boot set, with its own modules. */
#define DEBUG_DIR "netbsd.debug"
#define DEBUG_KERNEL DEBUG_DIR "/kernel"
#define DEBUG_MODULES DEBUG_DIR "/modules"

void
install_run(const char *program, ...)
{
	va_list ap;
	const char *argv[32];
	size_t n = 0;
	int status;
	pid_t pid;

	argv[n++] = program;
	va_start(ap, program);
	do {
		if (n == __arraycount(argv))
			errx(1, "too many command arguments");
		argv[n] = va_arg(ap, const char *);
	} while (argv[n++] != NULL);
	va_end(ap);
	pid = fork();
	if (pid < 0)
		err(1, "fork");
	if (pid == 0) {
		execv(program, __UNCONST(argv));
		warn("%s", program);
		_exit(1);
	}
	while (waitpid(pid, &status, 0) == -1)
		if (errno != EINTR)
			err(1, "waitpid");
	if (!WIFEXITED(status) || WEXITSTATUS(status))
		errx(1, "%s failed", program);
}

const char *
install_relpath(const char *v)
{
	const char *p = v;
	size_t n;
	if (!*v)
		errx(1, "empty path");
	do {
		n = strcspn(p, "/");
		if (!n || (n == 1 && *p == '.') || (n == 2 && !strncmp(p, "..", 2)) ||
		    n != strspn(p,
			     "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.+"))
			errx(1, "unsafe profile or artifact path: %s", v);
		p += n;
	} while (*p++ == '/');
	return v;
}

const char *
install_component(const struct eu_json *v)
{
	const char *s = eu_string(v);
	if (!s || !*s || *s == '-' || strchr(s, '/'))
		errx(1, "expected a file name");
	return install_relpath(s);
}

void
install_mkdirs(const char *root, const char *rel)
{
	char path[MAXPATHLEN], *p;
	struct stat st;
	slot_path(path, sizeof(path), root, install_relpath(rel));
	for (p = path + strlen(root) + (strcmp(root, "/") != 0);; p++) {
		int last = !*p;
		if (!last && *p != '/')
			continue;
		*p = 0;
		if ((mkdir(path, 0755) && errno != EEXIST) || lstat(path, &st) ||
		    !S_ISDIR(st.st_mode))
			errx(1, "invalid directory: %s", path);
		if (last)
			break;
		*p = '/';
	}
}

static void
hash_file(const char *dir, const char *leaf, char *sha)
{
	char path[MAXPATHLEN];
	struct stat st;
	slot_path(path, sizeof(path), dir, leaf);
	if (lstat(path, &st) || !S_ISREG(st.st_mode) || !SHA256_File(path, sha))
		errx(1, "cannot hash regular file %s", path);
}

/*
 * A set arrives as its release archive, or as the tar stream that the
 * controller rebuilt and verified.  The etc archive is also kept as the
 * record of the defaults, so it always arrives as released.
 */
static void
set_name(char *leaf, size_t size, const char *dir, const char *set)
{
	char path[MAXPATHLEN];
	if (strcmp(set, "etc")) {
		snprintf(leaf, size, "%s.tar.gz", set);
		slot_path(path, sizeof(path), dir, leaf);
		if (access(path, F_OK) == 0)
			return;
	}
	snprintf(leaf, size, "%s.tar.xz", set);
}

static struct eu_json *
read_json(const char *dir, const char *leaf)
{
	char path[MAXPATHLEN];
	struct eu_json *j;
	slot_path(path, sizeof(path), dir, leaf);
	if ((j = eu_json_file(path, 1024 * 1024)) == NULL)
		err(1, "%s", path);
	return j;
}

const struct eu_json *
install_array(const struct eu_json *j, const char *name)
{
	const struct eu_json *a = eu_get(j, name);
	if (!a || a->type != EU_ARRAY)
		errx(1, "expected array: %s", name);
	return a->child;
}

static int
has(const struct eu_json *array, const char *item)
{
	for (; array; array = array->next)
		if (!strcmp(install_component(array), item))
			return 1;
	return 0;
}

static void
check_target(const struct eu_json *a, const struct eu_json *b)
{
	const char *keys[] = {"abi", "arch", "runtime", "triplet"};
	for (size_t i = 0; i < __arraycount(keys); i++)
		if (strcmp(field(a, keys[i]), field(b, keys[i])))
			errx(1, "target %s mismatch", keys[i]);
}

/* A root-owned child below /var/tmp is protected by the sticky parent.
 * All entries below the selected directory must be private to its owner. */
void
install_trusted_input(const char *directory, const char *leaf)
{
	char path[MAXPATHLEN], *p;
	struct stat st;
	int last;
	if (directory[0] != '/' || strstr(directory, "/../") || strstr(directory, "/./"))
		errx(1, "invalid staging path");
	slot_path(path, sizeof(path), directory, leaf);
	for (p = path + 1;; p++) {
		last = !*p;
		if (!last && *p != '/')
			continue;
		*p = 0;
		if (lstat(path, &st) || st.st_uid ||
		    (last ? !S_ISREG(st.st_mode) : !S_ISDIR(st.st_mode)) ||
		    ((st.st_mode & 022) &&
			(last || !(st.st_mode & S_ISVTX) || strlen(path) >= strlen(directory))))
			errx(1, "untrusted staging path: %s", path);
		if (last)
			return;
		*p = '/';
	}
}

void
install_load_input(struct input *in, const struct slot *s, const char *kind, const char *dir)
{
	const struct eu_json *descriptor, *generation, *p, *sets, *want;
	struct stat st;
	char path[MAXPATHLEN], sha[65];
	int count = 0;
	memset(in, 0, sizeof(*in));
	in->dir = dir;
	in->local = !strcmp(kind, "prepare-kernel");
	if (!in->local && strcmp(kind, "prepare"))
		errx(1, "invalid installation mode");
	if (dir[0] != '/' || lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid ||
	    (st.st_mode & 022))
		errx(1, "staging requires a root-owned directory");
	if (in->local) {
		install_trusted_input(dir, "netbsd");
		for (p = install_array(s->profile, "modules"); p; p = p->next) {
			char member[MAXPATHLEN];
			if (snprintf(member, sizeof(member), "modules/%s.kmod", install_component(p)) >=
			    (int)sizeof(member))
				errx(1, "module path too long");
			install_trusted_input(dir, member);
		}
		check_loader_inputs(s, dir);
		hash_file(dir, "netbsd", sha);
		/* The same canonical bytes become the trial identity in the new root. */
		char receipt[160];
		int len = snprintf(receipt, sizeof(receipt),
		    "{\"schema\":\"" LOCAL "\",\"sha256\":\"%s\"}\n", sha);
		SHA256_Data((const uint8_t *)receipt, len, in->digest);
		return;
	}
	install_trusted_input(dir, "plan.json");
	in->plan = read_json(dir, "plan.json");
	if (strcmp(field(in->plan, "schema"), PLAN) ||
	    strcmp(field(in->plan, "profile"), field(s->profile, "profile")))
		errx(1, "incompatible installation plan");
	check_target(eu_get(in->plan, "target"), eu_get(s->profile, "target"));
	in->packages = install_array(in->plan, "packages");
	hash_file(dir, "plan.json", in->digest);
	descriptor = eu_get(in->plan, "os_update_sha256");
	if (!descriptor)
		errx(1, "missing OS selection");
	if (descriptor->type != EU_NULL) {
		install_trusted_input(dir, "update.json");
		in->os = read_json(dir, "update.json");
		hash_file(dir, "update.json", sha);
		if (!slot_hash(eu_string(descriptor)) || strcmp(sha, descriptor->text) ||
		    strcmp(field(in->os, "schema"), "emberbsd.os-update.v1") ||
		    strcmp(field(in->os, "profile"), field(s->profile, "profile")))
			errx(1, "OS descriptor does not match plan");
		check_target(eu_get(in->os, "target"), eu_get(s->profile, "target"));
		in->commit = field(in->os, "os_commit");
		if (strlen(in->commit) != 40 || strspn(in->commit, "0123456789abcdef") != 40 ||
		    strcmp(in->commit, field(in->plan, "os_commit")))
			errx(1, "invalid OS build identity");
		generation = eu_get(in->os, "generation");
		p = eu_get(in->plan, "os_generation");
		if (!generation || generation->type != EU_INTEGER || generation->integer < 1 ||
		    !p || p->type != EU_INTEGER || generation->integer != p->integer)
			errx(1, "OS generation mismatch");
		sets = eu_get(in->os, "sets");
		want = install_array(s->profile, "sets");
		if (!sets || sets->type != EU_OBJECT)
			errx(1, "missing distribution sets");
		for (p = sets->child; p; p = p->next) {
			if (!has(want, p->key) ||
			    (strcmp(p->key, "base") && strcmp(p->key, "etc") &&
				strcmp(p->key, "boot") && strcmp(p->key, "comp")))
				errx(1, "unexpected set: %s", p->key);
			count++;
		}
		for (p = want; p; p = p->next) {
			char setname[NAME_MAX + 1];
			set_name(setname, sizeof(setname), dir, install_component(p));
			install_trusted_input(dir, setname);
			if (!eu_get(sets, install_component(p)))
				errx(1, "missing distribution set");
			count--;
		}
		in->comp = has(want, "comp");
		if (count || !has(want, "etc") || !has(want, "base") || !has(want, "boot"))
			errx(1, "unsupported distribution set selection");
	} else if (!in->packages)
		errx(1, "empty update");
	for (p = in->packages; p; p = p->next) {
		const char *name = install_component(eu_get(p, "name"));
		const struct eu_json *manual = eu_get(p, "manual");
		if (manual && (manual->type != EU_BOOL || !manual->integer))
			errx(1, "invalid manual package selection");
		const struct eu_json *size = eu_get(p, "size");
		char leaf[NAME_MAX + 10];
		if (strlen(name) > NAME_MAX - 4 || !size || size->type != EU_INTEGER ||
		    size->integer <= 0 || !slot_hash(field(p, "sha256")))
			errx(1, "invalid package plan record");
		snprintf(leaf, sizeof(leaf), "packages/%s.tgz", name);
		install_trusted_input(dir, leaf);
		slot_path(path, sizeof(path), dir, leaf);
		hash_file(dir, leaf, sha);
		if (stat(path, &st) || st.st_size != size->integer ||
		    strcmp(sha, field(p, "sha256")))
			errx(1, "package differs from verified plan: %s", name);
	}
}

void
install_copy(const char *srcdir, const char *src, const char *dstdir, const char *dst,
    mode_t mode, enum install_method method)
{
	char a[MAXPATHLEN], b[MAXPATHLEN];
	check_parents(srcdir, src);
	check_parents(dstdir, dst);
	slot_path(a, sizeof(a), srcdir, src);
	slot_path(b, sizeof(b), dstdir, dst);
	install_file(a, b, mode, method);
}

static bool
has_attributes(const char *path)
{
	const int ns[] = {EXTATTR_NAMESPACE_USER, EXTATTR_NAMESPACE_SYSTEM};
	for (size_t i = 0; i < __arraycount(ns); i++) {
		ssize_t n = extattr_list_file(path, ns[i], NULL, 0);
		if (n > 0 || (n < 0 && errno != EOPNOTSUPP))
			return true;
	}
	return false;
}

/*
 * A site can explicitly select a signed replacement for a reviewed,
 * locally modified default. Never modify the running system, accept a
 * different digest or change a file's type, links, owner or permissions.
 */
static void
review_defaults(const struct input *in, const char *root, const char *old, const char *new)
{
	const char *dir[] = {root, new, old};
	struct eu_json *review = read_json(in->dir, "review.json");

	if (review->type != EU_OBJECT)
		errx(1, "expected a configuration review");
	for (const struct eu_json *p = review->child; p; p = p->next) {
		const char *leaf = install_relpath(p->key);
		char path[MAXPATHLEN], sum[65];
		mode_t mode = 0;
		if (strncmp(leaf, "etc/", 4))
			errx(1, "review requires an etc path");
		for (size_t j = 0; j < __arraycount(dir); j++) {
			struct stat st;
			check_parents(dir[j], leaf);
			slot_path(path, sizeof(path), dir[j], leaf);
			if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_uid ||
			    st.st_gid || st.st_nlink != 1 || (st.st_mode & 07022) ||
			    st.st_flags || (j && st.st_mode != mode) || has_attributes(path))
				errx(1, "unsafe reviewed configuration: %s", leaf);
			mode = st.st_mode;
			if (j < 2) {
				hash_file(dir[j], leaf, sum);
				if (strcmp(sum, field(p, j ? "release" : "local")))
					errx(1, "configuration review differs: %s", leaf);
			}
		}
		install_copy(new, leaf, root, leaf, mode & 0777, INSTALL_ATOMIC);
	}
	eu_json_free(review);
}

static void
update_sets(const struct input *in, const char *root, const char *work)
{
	char base[MAXPATHLEN], etc[MAXPATHLEN], comp[MAXPATHLEN], old[MAXPATHLEN], new[MAXPATHLEN],
	    baseline[MAXPATHLEN];
	char leaf[NAME_MAX + 1];
	set_name(leaf, sizeof(leaf), in->dir, "base");
	slot_path(base, sizeof(base), in->dir, leaf);
	slot_path(etc, sizeof(etc), in->dir, "etc.tar.xz");
	set_name(leaf, sizeof(leaf), in->dir, "comp");
	slot_path(comp, sizeof(comp), in->dir, leaf);
	slot_path(old, sizeof(old), work, "old");
	slot_path(new, sizeof(new), work, "new");
	slot_path(baseline, sizeof(baseline), root, DB "/etc.tar.xz");
	if (mkdir(old, 0700) || mkdir(new, 0700))
		err(1, "create defaults directories");
	/* A set is installed over a snapshot. Retire only the original service
	 * listed as obsolete by this signed successor. */
	char service[MAXPATHLEN];
	check_parents(root, "usr/libexec/ember-os-update");
	slot_path(service,sizeof(service),root,"usr/libexec/ember-os-update");
	if (access(service,F_OK)==0)
		install_run(STAGE_FFS, "obsolete-base", root, base, work, (const char *)NULL);
	install_run("/bin/tar", "-xpf", base, "-C", root, "--safe-writes", "--exclude", "./etc/*",
	    "--exclude", "./var/*", "--exclude", "./usr/pkg", "--exclude", "./usr/local",
	    "--exclude", "./libdata/firmware", "--exclude", "./usr/libdata/firmware", (const char *)NULL);
	install_run("/bin/tar", "-xpf", base, "-C", root, "--safe-writes", "./etc/release",
	    "./etc/mtree/set.base", (const char *)NULL);
	if (in->comp)
		install_run("/bin/tar", "-xpf", comp, "-C", root, "--safe-writes", (const char *)NULL);
	mode_t mask = umask(IMPLIED_UMASK);
	install_run("/bin/tar", "-xpf", baseline, "-C", old, (const char *)NULL);
	install_run("/bin/tar", "-xpf", etc, "-C", new, (const char *)NULL);
	(void)umask(mask);
	if (in->switching)
		review_defaults(in, root, old, new);
	merge_defaults(root, old, new);
	install_file(etc, baseline, 0600, INSTALL_ATOMIC);
	install_copy(in->dir, "update.json", root, DB "/os-release.json", 0600, INSTALL_ATOMIC);
}

static void
copy_module(const char *src, const char *from_dir, const char *root, const char *moddir,
    const char *name)
{
	char dir[MAXPATHLEN], leaf[NAME_MAX + 1], from[MAXPATHLEN], to[MAXPATHLEN];

	if (strlen(name) > NAME_MAX - 5)
		errx(1, "module name too long");
	snprintf(leaf, sizeof(leaf), "%s.kmod", name);
	slot_path(from, sizeof(from), from_dir, leaf);
	slot_path(dir, sizeof(dir), moddir, name);
	slot_path(to, sizeof(to), dir, leaf);
	install_mkdirs(root, dir);
	install_copy(src, from, root, to, 0444, INSTALL_ATOMIC);
}

/* A signed boot set can add drivers after the machine profile was installed. */
static void
additional_modules(const char *src, const char *from_dir, const char *root, const char *moddir,
    const struct eu_json *required)
{
	char dir[MAXPATHLEN], name[NAME_MAX + 1];
	struct dirent *entry;
	struct stat st;
	DIR *dp;

	slot_path(dir, sizeof(dir), src, from_dir);
	if (lstat(dir, &st) < 0) {
		if (errno == ENOENT && !required)
			return;
		err(1, "%s", dir);
	}
	if (!S_ISDIR(st.st_mode))
		errx(1, "invalid boot module directory: %s", dir);
	if ((dp = opendir(dir)) == NULL)
		err(1, "%s", dir);
	for (;;) {
		errno = 0;
		if ((entry = readdir(dp)) == NULL) {
			if (errno)
				err(1, "%s", dir);
			break;
		}
		const char *file = entry->d_name;
		if (!strcmp(file, ".") || !strcmp(file, ".."))
			continue;
		size_t len = strlen(file);
		if (len <= 5 || len > NAME_MAX || *file == '-' ||
		    strcmp(file + len - 5, ".kmod") ||
		    fstatat(dirfd(dp), file, &st, AT_SYMLINK_NOFOLLOW) ||
		    !S_ISREG(st.st_mode))
			errx(1, "invalid boot module: %s", file);
		memcpy(name, file, len - 5);
		name[len - 5] = '\0';
		install_relpath(name);
		if (!has(required, name))
			copy_module(src, from_dir, root, moddir, name);
	}
	if (closedir(dp))
		err(1, "%s", dir);
}

/*
 * Name the source revision of the modules next to them.  A service that loads
 * one of them compares it with kern.buildinfo.  The file belongs to this root,
 * so a rollback keeps the record of the modules that it starts.
 */
static void
record_revision(const char *work, const char *root, const char *moddir,
    const char *revision)
{
	char path[MAXPATHLEN], to[MAXPATHLEN];
	FILE *f;

	if (!revision[0])
		return;
	slot_path(path, sizeof(path), work, "REVISION");
	f = fopen(path, "w");
	if (f == NULL || fprintf(f, "%s\n", revision) < 0 || fclose(f))
		err(1, "%s", path);
	install_mkdirs(root, moddir);
	slot_path(to, sizeof(to), moddir, "REVISION");
	install_copy(work, "REVISION", root, to, 0444, INSTALL_ATOMIC);
}

/* "(NAME)" of a profile, or of its debug companion, as the built kernel says it. */
static void
kernel_tag(char *buf, size_t cap, const char *tag, const char *moddir, int switching, int debug)
{
	char named[MAXPATHLEN];
	int n;

	if (!debug)
		n = snprintf(named, sizeof(named), "%s", tag);
	else
		n = snprintf(named, sizeof(named), "%.*s_DEBUG)", (int)strlen(tag) - 1, tag);
	if (n < 0 || (size_t)n >= sizeof(named))
		errx(1, "kernel identity too long");
	if (switching) {
		/* The validated directory is stand/ARCH/MAJOR.MINOR/modules. */
		const char *version = strchr(moddir + 6, '/') + 1;
		int length = (int)strcspn(version, "/");
		n = snprintf(buf, cap, "NetBSD %.*s %s #", length, version, named);
	} else
		n = snprintf(buf, cap, "%s", named);
	if (n < 0 || (size_t)n >= cap)
		errx(1, "kernel identity too long");
}

/*
 * The debug kernel belongs to the build of the main kernel.  Remove the one of
 * the previous build, then install the one of this boot set, if it has one.
 */
static void
debug_files(const struct input *in, const char *src, const char *root,
    const struct eu_json *mods, const char *profile_tag, const char *moddir,
    const char *work)
{
	char path[MAXPATHLEN], tag[MAXPATHLEN];
	const struct eu_json *p;
	struct stat st;

	slot_path(path, sizeof(path), root, DEBUG_DIR);
	install_run("/bin/rm", "-rf", path, (const char *)NULL);
	slot_path(path, sizeof(path), src, DEBUG_DIR);
	if (lstat(path, &st) < 0) {
		if (errno != ENOENT)
			err(1, "%s", path);
		return;
	}
	if (!S_ISDIR(st.st_mode) || !in->os)
		errx(1, "invalid debug kernel directory: %s", path);
	kernel_tag(tag, sizeof(tag), profile_tag, moddir, in->switching, 1);
	check_parents(src, DEBUG_KERNEL);
	install_check_kernel(src, DEBUG_KERNEL, in->commit, tag, 0);
	install_mkdirs(root, DEBUG_MODULES);
	install_copy(src, DEBUG_KERNEL, root, DEBUG_KERNEL, 0555, INSTALL_ATOMIC);
	check_parents(src, DEBUG_MODULES "/module");
	additional_modules(src, DEBUG_MODULES, root, DEBUG_MODULES, mods);
	for (p = mods; p; p = p->next)
		copy_module(src, DEBUG_MODULES, root, DEBUG_MODULES, install_component(p));
	record_revision(work, root, DEBUG_MODULES, in->commit);
}

/*
 * The rc.d scripts of the board come with its boot set, because no OS set holds
 * them.  They belong to the device profile: an update replaces them.
 */
static void
board_scripts(const char *src, const char *root)
{
	char dir[MAXPATHLEN], to[MAXPATHLEN];
	struct dirent *entry;
	struct stat st;
	DIR *dp;

	slot_path(dir, sizeof(dir), src, "rc.d");
	if (lstat(dir, &st) < 0) {
		if (errno == ENOENT)
			return;
		err(1, "%s", dir);
	}
	if (!S_ISDIR(st.st_mode) || (dp = opendir(dir)) == NULL)
		errx(1, "invalid boot script directory: %s", dir);
	for (;;) {
		errno = 0;
		if ((entry = readdir(dp)) == NULL) {
			if (errno)
				err(1, "%s", dir);
			break;
		}
		const char *file = entry->d_name;
		if (!strcmp(file, ".") || !strcmp(file, ".."))
			continue;
		if (strspn(file, "abcdefghijklmnopqrstuvwxyz0123456789_") !=
		    strlen(file) || *file < 'a' || *file > 'z' ||
		    fstatat(dirfd(dp), file, &st, AT_SYMLINK_NOFOLLOW) ||
		    !S_ISREG(st.st_mode))
			errx(1, "invalid boot script: %s", file);
		(void)snprintf(to, sizeof(to), "etc/rc.d/%s", file);
		install_copy(dir, file, root, to, 0555, INSTALL_ATOMIC);
	}
	if (closedir(dp))
		err(1, "%s", dir);
}

/* Install the shared ELF kernel and modules before the adapter prepares its boot files. */
static void
boot_files(
    const struct slot *s, const struct input *in, const char *root, int dest, const char *work)
{
	const struct eu_json *p, *mods = install_array(s->profile, "modules");
	const char *moddir = install_relpath(field(s->profile, "module_directory"));
	const char *src = in->dir;
	char tmp[MAXPATHLEN], bundle[MAXPATHLEN], path[MAXPATHLEN];
	const char *tag = field(s->profile, "kernel");
	FILE *f;
	char *line = NULL;
	size_t cap = 0;

	if (in->os) {
		slot_path(tmp, sizeof(tmp), work, "boot");
		if (mkdir(tmp, 0700))
			err(1, "%s", tmp);
		char leaf[NAME_MAX + 1];
		set_name(leaf, sizeof(leaf), in->dir, "boot");
		slot_path(bundle, sizeof(bundle), in->dir, leaf);
		install_run("/bin/tar", "-xpf", bundle, "-C", tmp, (const char *)NULL);
		src = tmp;
	}
	if (in->os || in->local) {
		char ident[MAXPATHLEN];
		kernel_tag(ident, sizeof(ident), tag, moddir, in->switching, 0);
		install_check_kernel(src, "netbsd", in->commit, ident, 0);
		install_copy(src, "netbsd", root, "netbsd", 0555, INSTALL_ATOMIC);
		if (in->os)
			board_scripts(src, root);
		if (in->switching) {
			/* The DRM 5.6 and 6.18 panel drivers have different names. */
			static const char *const panel[][2] = {
				{ "efidrm", "efidrm618" }, { "efidrm618", "efidrm" },
			};
			for (size_t i = 0; i < __arraycount(panel); i++)
				if (!has(mods, panel[i][0]) && has(mods, panel[i][1]))
					install_rename_module(root, panel[i][0],
					    panel[i][1]);
		}
		slot_path(path, sizeof(path), root, "etc/modules.conf");
		f = fopen(path, "r");
		if (!f && errno != ENOENT)
			err(1, "%s", path);
		while (f && getline(&line, &cap, f) >= 0) {
			char *first;
			line[strcspn(line, "#")] = 0;
			first = strtok(line, " \t\r\n");
			if (first && !has(mods, first))
				errx(1, "release has no configured module: %s", first);
		}
		if (f && (ferror(f) || fclose(f)))
			err(1, "%s", path);
		free(line);
		/*
		 * The staging script runs with umask 077.  Any user reads the
		 * record next to the modules, as in the base of an image.
		 */
		mode_t mask = umask(022);
		check_parents(root, moddir);
		slot_path(path, sizeof(path), root, moddir);
		install_run("/bin/rm", "-rf", path, (const char *)NULL);
		/* Check all file types before opening any required module. */
		if (in->os)
			additional_modules(src, "modules", root, moddir, mods);
		for (p = mods; p; p = p->next)
			copy_module(src, "modules", root, moddir, install_component(p));
		/* A signed release names its commit; a local kernel its build. */
		char revision[REVISION_LEN];
		if (in->os)
			strlcpy(revision, in->commit, sizeof(revision));
		else
			install_kernel_revision(src, "netbsd", revision);
		record_revision(work, root, moddir, revision);
		debug_files(in, src, root, mods, tag, moddir, work);
		(void)umask(mask);
	}
	install_loader_files(s, dest, in->os || in->local ? src : NULL, in->commit);
}

/* Remove private package copies on both success and pkg_add failure. */
static char package_dir[MAXPATHLEN];

static void
clean_packages(void)
{
	if (!package_dir[0])
		return;
	DIR *dir = opendir(package_dir);
	if (dir != NULL) {
		struct dirent *e;
		while ((e = readdir(dir)) != NULL)
			if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") &&
			    unlinkat(dirfd(dir), e->d_name, 0) == -1)
				warn("remove %s/%s", package_dir, e->d_name);
		closedir(dir);
	}
	if (rmdir(package_dir))
		warn("remove %s", package_dir);
	package_dir[0] = 0;
}

static void
packages(const struct input *in, const char *root)
{
	char pkgs[MAXPATHLEN], tmp[MAXPATHLEN], config[MAXPATHLEN], src[MAXPATHLEN],
	    dst[MAXPATHLEN];
	const struct eu_json *p;
	char inside[MAXPATHLEN], db[40] = ROOTDB;
	mode_t saved_mask;
	FILE *f;
	if (!in->packages)
		return;
	check_parents(root, "var/tmp/incoming");
	slot_path(tmp, sizeof(tmp), root, "var/tmp/ember-pkgs.XXXXXXXX");
	if (atexit(clean_packages) || !mkdtemp(tmp))
		err(1, "make package stage");
	strlcpy(package_dir, tmp, sizeof(package_dir));
	slot_path(config, sizeof(config), tmp, "pkg_install.conf");
	if (!(f = fopen(config, "wx")) ||
	    fputs("VERIFIED_INSTALLATION=always\nCERTIFICATE_ANCHOR_PKGS=/etc/openssl/"
		  "emberbsd-release-root.pem\n",
		f) == EOF ||
	    fclose(f))
		err(1, "%s", config);
	strlcpy(inside, !strcmp(root, "/") ? tmp : tmp + strlen(root), sizeof(inside));
	if (setenv("PKG_PATH", inside, 1) || setenv("PKG_DBDIR", db, 1))
		err(1, "package environment");
	slot_path(pkgs, sizeof(pkgs), in->dir, "packages");
	for (p = in->packages; p; p = p->next) {
		char leaf[NAME_MAX + 1], sha[65];
		const char *name = install_component(eu_get(p, "name"));
		snprintf(leaf, sizeof(leaf), "%s.tgz", name);
		slot_path(src, sizeof(src), pkgs, leaf);
		slot_path(dst, sizeof(dst), tmp, leaf);
		install_file(src, dst, 0600, INSTALL_ATOMIC);
		if (!SHA256_File(dst, sha) || strcmp(sha, field(p, "sha256")))
			errx(1, "staged package hash mismatch: %s", name);
	}
	struct pkg_change *plan = install_pkg_plan(in->packages, root, inside);
	size_t index = 0;
	/* pkg_add creates implicit parent directories with the caller's mask. */
	saved_mask = umask(022);
	install_mkdirs(root, "usr/pkg/pkgdb");
	for (p = in->packages; p; p = p->next) {
		struct pkg_change *change = &plan[index++];
		const char *name = change->name;
		char leaf[NAME_MAX + 1], conf[MAXPATHLEN];
		bool manual = change->manual;
		snprintf(leaf, sizeof(leaf), "%s.tgz", name);
		slot_path(conf, sizeof(conf), inside, "pkg_install.conf");
		slot_path(src, sizeof(src), root, "usr/pkg/pkgdb");
		slot_path(dst, sizeof(dst), src, name);
		slot_path(src, sizeof(src), dst, "+CONTENTS");
		if (access(src, R_OK) || !manual) {
			slot_path(dst, sizeof(dst), inside, leaf);
			const char *flags = change->automatic ? "-Au" : "-u";
			if (change->coordinated)
				flags = change->automatic ? "-AuD" : "-uD";
			install_run("/usr/sbin/chroot", root, "/usr/sbin/pkg_add",
			    flags, "-K", db, "-C", conf, dst, (const char *)NULL);
		}
		if (manual)
			install_run("/usr/sbin/chroot", root, "/usr/sbin/pkg_admin", "-K", db, "unset",
			    "automatic", name, (const char *)NULL);
		if (access(src, R_OK))
			errx(1, "package was not registered: %s", name);
		free(change->installed);
	}
	free(plan);
	(void)umask(saved_mask);
	clean_packages();
}

/* Preserve unmodified fstab options, comments and spacing. */
struct mount_row {
	const char *where, *type, *from, *next;
	unsigned int count;
};

static void
fstab(const struct slot *s, const char *root, int dest, const char *pkg, const char *next)
{
	char path[MAXPATHLEN], temp[MAXPATHLEN], oldroot[MAXPATHLEN], newroot[MAXPATHLEN];
	char data[MAXPATHLEN], *line = NULL;
	size_t cap = 0, nrows = pkg ? 4 : 1;
	FILE *in, *out;
	struct stat st;
	int fd;

	if (snprintf(oldroot, sizeof(oldroot), "NAME=%s", s->label[s->running]) >= (int)sizeof(oldroot) ||
	    snprintf(newroot, sizeof(newroot), "NAME=%s", s->label[dest]) >= (int)sizeof(newroot))
		errx(1, "root label too long");
	if (pkg && snprintf(data, sizeof(data), "NAME=%s", field(s->profile, "shared_data")) >=
	    (int)sizeof(data))
		errx(1, "data label too long");
	struct mount_row rows[] = {
		{ "/", "ffs", oldroot, newroot, 0 }, { "/data", "ffs", data, data, 0 },
		{ "/usr/pkg", "null", pkg, next, 0 }, { "/home", "null", "/data/home", "/data/home", 0 }
	};

	check_parents(root, "etc/fstab");
	slot_path(path, sizeof(path), root, "etc/fstab");
	slot_path(temp, sizeof(temp), root, "etc/.fstab.XXXXXXXX");
	if (lstat(path, &st) || !S_ISREG(st.st_mode) || !(in = fopen(path, "r")) ||
	    (fd = mkstemp(temp)) < 0 || !(out = fdopen(fd, "w")))
		err(1, "fstab");
	while (getline(&line, &cap, in) >= 0) {
		char *start = line + strspn(line, " \t"), *save;
		char *copy = strdup(start);
		if (!copy)
			err(1, "fstab");
		char *src = strtok_r(copy, " \t\r\n", &save);
		char *point = strtok_r(NULL, " \t\r\n", &save);
		char *type = strtok_r(NULL, " \t\r\n", &save);
		const char *replacement = NULL;
		for (size_t i = 0; src && *src != '#' && point && i < nrows; i++) {
			struct mount_row *row = &rows[i];
			if (strcmp(point, row->where))
				continue;
			if (!type || strcmp(type, row->type) || strcmp(src, row->from) ||
			    ++row->count != 1 || (i > 1 && !rows[1].count))
				errx(1, "unexpected fstab entry for %s", point);
			replacement = row->next;
			break;
		}
		if (replacement) {
			if (fprintf(out, "%.*s%s%s", (int)(start - line), line, replacement,
			    start + strlen(src)) < 0)
				err(1, "fstab");
		} else if (fputs(line, out) == EOF)
			err(1, "fstab");
		free(copy);
	}
	for (size_t i = 0; i < nrows; i++)
		if (rows[i].count != 1)
			errx(1, "missing fstab entry for %s", rows[i].where);
	if (ferror(in) || fclose(in) || fflush(out) || fchown(fd, st.st_uid, st.st_gid) ||
	    fchmod(fd, st.st_mode & 07777) || fsync(fd) || fclose(out) || rename(temp, path))
		err(1, "install fstab");
	free(line);
}

static bool
at_or_below(const char *path, const char *directory)
{
	size_t n = strlen(directory);
	return !strncmp(path, directory, n) && (path[n] == 0 || path[n] == '/');
}

/* Report the device only while both application trees are safe to stage. */
static void
package_mounts(const char *current, const char *point)
{
	struct eu_json *profile = slot_profile();
	const char *active = slot_shared_data(profile);
	const char *state = "/data/.ember-package-state";
	struct statvfs *all;
	const char *dev = NULL;

	if (!active || strcmp(active, current))
		errx(1, "incorrect active package tree");
	int count = getmntinfo(&all, MNT_NOWAIT);
	if (count <= 0)
		err(1, "mount table");
	for (int i = 0; i < count; i++) {
		const char *to = all[i].f_mntonname, *from = all[i].f_mntfromname;
		if (!strcmp(to, "/data"))
			dev = from;
		if (at_or_below(to, point) || at_or_below(to, state) ||
		    at_or_below(from, state) || !strcmp(from, "/data") ||
		    ((at_or_below(from, "/data/pkg") || at_or_below(from, "/data/pkg.alt")) &&
		    (strcmp(to, "/usr/pkg") || strcmp(from, active))))
			errx(1, "unexpected mount at %s", to);
	}
	if (!dev)
		errx(1, "missing data device");
	puts(dev);
	eu_json_free(profile);
}

/* Distinguish a missing mount from an occupied mount point during cleanup. */
static int
mounted_from(const char *point, const char *source, const char *type)
{
	struct statvfs *all;
	bool found = false;
	int count = getmntinfo(&all, MNT_NOWAIT);
	if (count <= 0)
		err(1, "mount table");
	for (int i = 0; i < count; i++) {
		if (strcmp(all[i].f_mntonname, point))
			continue;
		if (found || strcmp(all[i].f_mntfromname, source) ||
		    strcmp(all[i].f_fstypename, type))
			return 1;
		found = true;
	}
	return found ? 0 : 3;
}

/* Persist a state marker or its parent before the next rename. */
static void
sync_metadata(const char *path)
{
	char canonical[MAXPATHLEN];
	struct stat st;
	int fd;

	if (!realpath(path, canonical) || strcmp(canonical, path) ||
	    (strcmp(path, "/data") && !at_or_below(path, "/data/.ember-package-state")))
		errx(1, "invalid metadata path");
	fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) ||
	    fsync(fd) || close(fd))
		err(1, "sync %s", path);
}

static void
check_mount(const struct slot *s, int dest, const char *root, const char *pkg)
{
	struct statvfs mount, *all;
	size_t n = strlen(root);
	if (statvfs(root, &mount) || strcmp(mount.f_mntonname, root) ||
	    strcmp(mount.f_mntfromname, s->device[dest]) || strcmp(mount.f_fstypename, "ffs") ||
	    dest == s->running)
		errx(1, "incorrect mounted destination");
	int count = getmntinfo(&all, MNT_NOWAIT);
	if (count <= 0)
		err(1, "mount table");
	unsigned int found = 0;
	for (int i = 0; i < count; i++) {
		const char *point = all[i].f_mntonname;
		if (strncmp(point, root, n) || point[n] != '/')
			continue;
		if (!pkg || strcmp(point + n, "/usr/pkg") || strcmp(all[i].f_fstypename, "null") ||
		    strcmp(all[i].f_mntfromname, pkg) || ++found != 1)
			errx(1, "unexpected nested mount in inactive root");
	}
	if (pkg && !found)
		errx(1, "candidate package mount missing");
	if (s->good != s->running || s->back != s->running || s->next >= 0 || s->prepared >= 0)
		errx(1, "the inactive slot must be disarmed before installation");
}

/* Only the inactive root may take the new OS identity. */
static void
switch_profile(const struct input *in, const char *root)
{
	char path[MAXPATHLEN];

	install_copy(in->dir, "profile.json", root, "etc/ember-update-profile.json",
	    0644, INSTALL_ATOMIC);
	install_copy(in->dir, "os-seen.json", root, DB "/os-seen.json", 0600,
	    INSTALL_ATOMIC);
	/* The new generation exceeds both old floors. The old slot retains them. */
	const char *old[] = {DB "/os-bad.json", DB "/local-kernel.json"};
	for (size_t i = 0; i < __arraycount(old); i++) {
		slot_path(path, sizeof(path), root, old[i]);
		if (unlink(path) && errno != ENOENT)
			err(1, "%s", path);
	}
}

static void
populate(const struct slot *s, int dest, const struct input *in, const char *root, bool pkg_only)
{
	char work[MAXPATHLEN], path[MAXPATHLEN], sha[65];
	const char *pkg = slot_shared_data(s->profile);
	const char *next = pkg;
	if (pkg && in->packages)
		next = strcmp(pkg, "/data/pkg") == 0 ? "/data/pkg.alt" : "/data/pkg";
	char canonical[MAXPATHLEN];
	const char *tail;
	struct stat parent;
	if (!realpath(root, canonical) || strcmp(canonical, root) ||
	    strncmp(root, STAGE_PREFIX, sizeof(STAGE_PREFIX) - 1) ||
	    (tail = strchr(root + sizeof(STAGE_PREFIX) - 1, '/')) == NULL ||
	    strcmp(tail, "/root"))
		errx(1, "expected private stage root");
	if (pkg_only && (!pkg || !in->packages || in->os || in->local))
		errx(1, "expected a separate shared-volume package plan");
	check_mount(s, dest, root, pkg_only ? next : NULL);
	strlcpy(work, root, sizeof(work));
	char *slash = strrchr(work, '/');
	if (!slash || strcmp(slash, "/root"))
		errx(1, "expected private work directory");
	*slash = 0;
	if (lstat(work, &parent) || !S_ISDIR(parent.st_mode) || parent.st_uid || (parent.st_mode & 077))
		errx(1, "untrusted stage directory");
	if (pkg_only) {
		packages(in, root);
		return;
	}
	install_mkdirs(root, DB);
	if (in->os)
		update_sets(in, root, work);
	boot_files(s, in, root, dest, work);
	if (s->efi) {
		/* A package plan keeps the kernels of the running root. */
		struct stat debug;
		slot_path(path, sizeof(path), root, DEBUG_KERNEL);
		int has_debug = !lstat(path, &debug);
		if (!has_debug && errno != ENOENT)
			err(1, "%s", path);
		install_sync_debug_menu(s->markers, dest, has_debug);
	}
	if (pkg && in->os && in->packages)
		errx(1, "this profile needs separate OS and application plans");
	if (pkg && in->packages)
		install_run("/usr/libexec/ember-stage-packages", pkg, root, "prepare",
		    dest ? "B" : "A", in->dir, (const char *)NULL);
	else
		packages(in, root);
	fstab(s, root, dest, pkg, next);
	if (in->switching)
		switch_profile(in, root);
	if (in->local) {
		hash_file(root, "netbsd", sha);
		slot_path(path, sizeof(path), root, DB "/local-kernel.json");
		int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
		if (fd < 0 ||
		    dprintf(fd, "{\"schema\":\"" LOCAL "\",\"sha256\":\"%s\"}\n", sha) < 0 ||
		    fsync(fd) || close(fd))
			err(1, "%s", path);
		install_copy(root, DB "/local-kernel.json", root, DB "/installed.json", 0600, INSTALL_ATOMIC);
	} else
		install_copy(in->dir, "plan.json", root, DB "/installed.json", 0600, INSTALL_ATOMIC);
	hash_file(root, DB "/installed.json", sha);
	if (strcmp(sha, in->digest))
		errx(1, "installed plan readback failed");
}

static void
require_native(const char *root, const char *rel, int mode)
{
	char path[MAXPATHLEN];
	check_parents(root, rel);
	slot_path(path, sizeof(path), root, rel);
	if (access(path, mode))
		err(1, "the release does not provide %s", rel);
}

/*
 * Fill a freshly extracted slot B.  The caller has mounted B at ROOT and
 * written the base, etc and comp sets, local settings and fstab.  This
 * installs the kernel, packages and receipts, with the plan last.
 */
void
install_adopt_populate(const struct slot *s, const struct input *in, const char *root,
    const char *work)
{
	char sha[65];

	if (!in->os || !s->efi)
		errx(1, "adoption needs an OS update for an EFI profile");
	install_mkdirs(root, DB);
	boot_files(s, in, root, 1, work);
	packages(in, root);
	require_native(root, "usr/sbin/ember-update", X_OK);
	require_native(root, "usr/libexec/ember-os-slot", X_OK);
	require_native(root, "usr/libexec/ember-install-slot", X_OK);
	require_native(root, "usr/libexec/ember-stage-ffs", X_OK);
	require_native(root, "etc/rc.d/ember_update", X_OK);
	require_native(root, "etc/openssl/emberbsd-release-root.pem", R_OK);
	install_copy(in->dir, "etc.tar.xz", root, DB "/etc.tar.xz", 0600, INSTALL_ATOMIC);
	install_copy(in->dir, "update.json", root, DB "/os-release.json", 0600, INSTALL_ATOMIC);
	/* The plan is the commit record of the slot. */
	install_copy(in->dir, "plan.json", root, DB "/installed.json", 0600, INSTALL_ATOMIC);
	hash_file(root, DB "/installed.json", sha);
	if (strcmp(sha, in->digest))
		errx(1, "installed plan readback failed");
}

int
main(int argc, char **argv)
{
	struct slot s;
	struct input in;
	char work[] = STAGE_PREFIX "XXXXXXXX";
	char dir[MAXPATHLEN];
	int dest, pos;
	if (argc >= 2 && !strcmp(argv[1], "adopt"))
		return install_adopt(argc - 1, argv + 1);
	if (argc == 3 && !strcmp(argv[1], "sync-file") && geteuid() == 0) {
		sync_metadata(argv[2]);
		return 0;
	}
	if (argc == 4 && !strcmp(argv[1], "package-mounts") && geteuid() == 0) {
		package_mounts(argv[2], argv[3]);
		return 0;
	}
	if (argc == 5 && !strcmp(argv[1], "mounted-from") && geteuid() == 0)
		return mounted_from(argv[2], argv[3], argv[4]);
	if (argc == 4 && !strcmp(argv[1], "delta")) {
		char target[MAXPATHLEN], snap[MAXPATHLEN];
		struct statvfs m;
		struct stat st;
		if (geteuid() || !realpath(argv[3], dir) || strcmp(dir, argv[3]) ||
		    strncmp(dir, STAGE_PREFIX, sizeof(STAGE_PREFIX) - 1) ||
		    strchr(dir + sizeof(STAGE_PREFIX) - 1, '/') ||
		    lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 077))
			errx(1, "expected private stage directory");
		slot_layout(&s);
		slot_path(target, sizeof(target), dir, "root");
		slot_path(snap, sizeof(snap), dir, "snapshot");
		check_mount(&s, slot_id(argv[2]), target, NULL);
		if (statvfs(snap, &m) || strcmp(m.f_mntonname, snap) ||
		    strcmp(m.f_fstypename, "ffs") || !(m.f_flag & ST_RDONLY) ||
		    strncmp(m.f_mntfromname, "/dev/fss", sizeof("/dev/fss") - 1) ||
		    !m.f_mntfromname[sizeof("/dev/fss") - 1] ||
		    strspn(m.f_mntfromname + sizeof("/dev/fss") - 1, "0123456789") !=
		    strlen(m.f_mntfromname + sizeof("/dev/fss") - 1))
			errx(1, "expected a read-only FFS snapshot");
		install_delta(snap, target);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "packages")) {
		if (geteuid() != 0)
			errx(1, "package installation requires root");
		slot_lock();
		s.profile = slot_profile();
		if (eu_profile_adapter(s.profile) != EU_ADAPTER_SINGLE)
			errx(1, "live package update requires a single-root profile");
		(void)slot_shared_data(s.profile);
		install_load_input(&in, &s, "prepare", argv[2]);
		const struct eu_json *gen = eu_get(in.plan, "os_generation"),
				     *commit = eu_get(in.plan, "os_commit");
		if (in.os || !gen || gen->type != EU_INTEGER || gen->integer || !commit ||
		    commit->type != EU_NULL)
			errx(1, "single-root installation accepts only packages");
		packages(&in, "/");
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "inspect")) {
		if (geteuid() != 0)
			errx(1, "slot inspection requires root");
		slot_lock();
		slot_layout(&s);
		dest = slot_id(argv[2]);
		if (dest == s.running)
			errx(1, "slot %c is the running system", 'A' + dest);
		install_inspect(&s, dest);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "revert")) {
		if (geteuid() != 0)
			errx(1, "rollback requires root");
		slot_lock();
		slot_layout(&s);
		dest = slot_id(argv[2]);
		slot_inactive(&s, dest);
		install_revert(&s, dest);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "arm-repaired")) {
		if (geteuid() != 0)
			errx(1, "arming a repaired trial requires root");
		slot_lock();
		slot_layout(&s);
		dest = slot_id(argv[2]);
		slot_inactive(&s, dest);
		if (!eu_get(s.profile, "shared_data"))
			errx(1, "a repaired trial requires shared data");
		install_arm_repaired(&s, dest);
		return 0;
	}
	const char *health = NULL;
	if (argc == 6 && !strcmp(argv[1], "prepare") &&
	    !strcmp(argv[4], "--retry-health")) {
		health = argv[5];
		if (!slot_hash(health))
			errx(1, "invalid health hook digest");
		argc -= 2;
	}
	/* The last option allows the loss of a system that is not ours. */
	bool foreign = argc == 5 && !strcmp(argv[4], "--overwrite-foreign");
	if (foreign)
		argc--;
	bool pkg_only = argc == 6 && !strcmp(argv[1], "populate-packages");
	bool mounted = argc == 6 && (!strcmp(argv[1], "populate") || pkg_only);
	if (geteuid() != 0 || (!mounted && argc != 4))
		errx(1, "usage: ember-install-slot packages DIRECTORY | "
		    "inspect|revert|arm-repaired A|B | "
		    "prepare|prepare-kernel|prepare-profile A|B DIRECTORY "
		    "[--overwrite-foreign] | prepare A|B DIRECTORY --retry-health SHA256");
	pos = mounted ? 3 : 1;
	dest = slot_id(argv[pos + 1]);
	if (!realpath(argv[pos + 2], dir))
		err(1, "%s", argv[pos + 2]);
	if (!mounted)
		slot_lock();
	slot_layout(&s);
	int switching = !strcmp(argv[pos], "prepare-profile");
	if (switching) {
		install_trusted_input(dir, "profile.json");
		install_trusted_input(dir, "review.json");
		install_trusted_input(dir, "os-seen.json");
		struct eu_json *next = read_json(dir, "profile.json");
		if (!eu_profile_transition(s.profile, next))
			errx(1, "profile switch would change device settings");
		/* slot_layout has already validated the unchanged physical layout. */
		s.profile = next;
	}
	install_load_input(&in, &s, switching ? "prepare" : argv[pos], dir);
	if (switching) {
		struct eu_json *seen = read_json(dir, "os-seen.json");
		const struct eu_json *gen = eu_get(seen, "generation");
		if (!in.os || in.packages || pkg_only ||
		    strcmp(field(seen, "profile"), field(s.profile, "profile")) ||
		    !slot_hash(field(seen, "sha256")) || !gen || gen->type != EU_INTEGER ||
		    gen->integer != eu_get(in.os, "generation")->integer)
			errx(1, "profile switch requires a matching OS-only plan");
		eu_json_free(seen);
		in.switching = 1;
	}
	if (mounted) {
		populate(&s, dest, &in, argv[2], pkg_only);
		return 0;
	}
	if (health != NULL && (in.os || in.local || !in.packages ||
	    !eu_get(s.profile, "shared_data")))
		errx(1, "a repaired trial requires an application-only plan with shared data");
	if (eu_get(s.profile, "shared_data") && in.os && in.packages)
		errx(1, "this profile needs separate OS and application plans");
	slot_inactive(&s, dest);
	/* Keep the FFS snapshot and extracted sets off the runtime tmpfs.
	 * The snapshot walk already excludes the contents of /var/tmp. */
	char canonical[MAXPATHLEN];
	struct stat parent, root;
	if (!realpath(STAGE_PARENT, canonical) || strcmp(canonical, STAGE_PARENT) ||
	    stat(canonical, &parent) || !S_ISDIR(parent.st_mode) || parent.st_uid ||
	    ((parent.st_mode & 022) && !(parent.st_mode & S_ISVTX)) ||
	    stat("/", &root) || parent.st_dev != root.st_dev)
		errx(1, "expected a protected %s on the active root", STAGE_PARENT);
	install_claim(&s, dest, foreign, in.digest, health);
	if (!mkdtemp(work))
		err(1, "create slot work directory");
	slot_begin_prepare(&s, dest);
	install_run(STAGE_FFS, work, s.device[dest],
	    !in.os && !in.local ? "packages" : "full", argv[pos], argv[pos + 1], dir,
	    eu_get(s.profile, "shared_data") ? "shared" : (const char *)NULL, (const char *)NULL);
	slot_receipt(&s, dest, in.digest);
	install_release_claim(&s);
	return 0;
}
