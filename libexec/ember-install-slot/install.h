/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef EMBER_INSTALL_H
#define EMBER_INSTALL_H
#include <stdbool.h>

#include "slot.h"
/* 40 hex digits, "-modified" and the terminator. */
#define REVISION_LEN	50

struct input {
	const struct eu_json *plan, *os, *packages;
	const char *dir, *commit;
	int local, comp, switching;
	char digest[65];
};
struct pkg_change {
	const char *name;
	char *installed;
	int manual, automatic, coordinated;
};
struct pkg_change *install_pkg_plan(const struct eu_json *, const char *, const char *);
void install_run(const char *, ...);
void install_load_input(struct input *, const struct slot *, const char *, const char *);
void install_adopt_populate(const struct slot *, const struct input *, const char *,
    const char *);
int install_adopt(int, char **);
int install_files_equal(const char *, const char *);
void install_inspect(const struct slot *, int);
void install_claim(const struct slot *, int, bool, const char *, const char *);
void install_arm_repaired(struct slot *, int);
void install_release_claim(const struct slot *);
void install_revert(const struct slot *, int);
/* The rollback to a system with an older update client. */
bool install_client_holds(const char *);
void install_stop_old_service(const char *);
int loader_present(const struct slot *, int);
void install_delta(const char *, char *);
/*
 * tar makes a directory that an archive implies, but does not record, with the
 * umask applied to 0777 or to 0775 (libarchive).  Extract the release defaults
 * with IMPLIED_UMASK.  Both bases then give IMPLIED_MODE, which tells
 * merge_defaults() that the release declares nothing about the directory.
 */
#define IMPLIED_UMASK	0202
#define IMPLIED_MODE	(0777 & ~IMPLIED_UMASK)
void merge_defaults(const char *, const char *, const char *);
void install_rename_module(const char *, const char *, const char *);
int install_debug_menu(const char *, char *, size_t, char, int);
void install_sync_debug_menu(const char *, int, int);
enum install_method { INSTALL_ATOMIC, INSTALL_INACTIVE };
void install_file(const char *, const char *, mode_t, enum install_method);
void check_parents(const char *, const char *);
const char *install_relpath(const char *);
const char *install_component(const struct eu_json *);
const struct eu_json *install_array(const struct eu_json *, const char *);
void install_mkdirs(const char *, const char *);
void install_trusted_input(const char *, const char *);
void install_copy(const char *, const char *, const char *, const char *, mode_t, enum install_method);
void install_check_kernel(const char *, const char *, const char *, const char *, int);
void install_kernel_revision(const char *, const char *, char [REVISION_LEN]);
void check_loader_inputs(const struct slot *, const char *);
void install_loader_files(const struct slot *, int, const char *, const char *);
#endif
