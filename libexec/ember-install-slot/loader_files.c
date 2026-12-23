/* SPDX-License-Identifier: BSD-2-Clause */
/* Files consumed by firmware before the kernel opens its FFS root. */
#include <sys/param.h>
#include <sys/stat.h>

#include <err.h>
#include <string.h>

#include "install.h"

static const char *
loader_kernel(const struct slot *s, int *raw)
{
	const struct eu_json *target = eu_get(s->profile, "target");
	const char *arch = target ? eu_string(eu_get(target, "arch")) : NULL;
	if (arch && strcmp(arch, "earmv7hf") == 0) {
		*raw = 2;
		return "netbsd.ub";
	}
	*raw = 1;
	return "netbsd.img";
}

static const char *
loader_tree(const struct eu_json *p)
{
	const char *s = eu_string(p);
	if (!s)
		errx(1, "invalid hardware profile list");
	return install_relpath(s);
}

void
check_loader_inputs(const struct slot *s, const char *dir)
{
	int raw;
	if (s->efi)
		return;	/* efiboot reads the ELF already checked on FFS. */
	install_trusted_input(dir, loader_kernel(s, &raw));
	for (const struct eu_json *p = install_array(s->profile, "trees"); p; p = p->next)
		install_trusted_input(dir, loader_tree(p));
}

void
install_loader_files(const struct slot *s, int dest, const char *source, const char *commit)
{
	char b[MAXPATHLEN], d[MAXPATHLEN];
	const char *boot = dest ? "/boot/os-b" : "/boot";
	const char *src = source;
	const char *kernel;
	const struct eu_json *p;
	int raw;
	if (s->efi)
		return;
	if (dest)
		install_mkdirs("/boot", "os-b");
	const char *trees = install_relpath(field(s->profile, "tree_directory"));
	install_mkdirs(boot, trees);
	if (!source)
		src = s->running ? "/boot/os-b" : "/boot";
	kernel = loader_kernel(s, &raw);
	install_check_kernel(src, kernel, commit, field(s->profile, "kernel"), raw);
	install_copy(src, kernel, boot, kernel, 0644, INSTALL_INACTIVE);
	for (p = install_array(s->profile, "trees"); p; p = p->next) {
		const char *tree = loader_tree(p);
		const char *slash = strrchr(tree, '/');
		slot_path(b, sizeof(b), trees, tree);
		if (slash) {
			char sub[MAXPATHLEN];
			size_t len = (size_t)(slash - tree);
			if (len >= sizeof(sub))
				errx(1, "tree path too long: %s", tree);
			memcpy(sub, tree, len);
			sub[len] = '\0';
			slot_path(d, sizeof(d), trees, sub);
			install_mkdirs(boot, d);
		}
		install_copy(src, source ? tree : b, boot, b, 0644, INSTALL_INACTIVE);
	}
}

/* The boot files of a slot stay until the installer prepares it again. */
int
loader_present(const struct slot *s, int dest)
{
	char path[MAXPATHLEN];
	struct stat st;
	int raw;

	slot_path(path, sizeof(path), dest ? "/boot/os-b" : "/boot",
	    loader_kernel(s, &raw));
	return !lstat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0;
}
