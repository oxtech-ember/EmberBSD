/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef EMBER_ADOPT_CHECK_H
#define EMBER_ADOPT_CHECK_H
#include <stddef.h>

/* A GPT label: 1 to 36 characters, starting with a letter or digit. */
int adopt_label_ok(const char *);
/* A loader reset provider name. */
int adopt_provider_ok(const char *);
/* A loader argument. Only -v and, on aarch64, console=NAME. */
int adopt_arg_ok(const char *, const char *);
/* A relative path below the root, without dot components. */
int adopt_path_ok(const char *);
/* A path that the carry list must not copy into slot B. */
int adopt_path_reserved(const char *);
/* The EFI loader file name for an architecture, or NULL. */
const char *adopt_loader_name(const char *);
/* Check the PE header of a production EFI loader for an architecture. */
int adopt_efi_ok(const unsigned char *, size_t, const char *);
/* Format a loader menu. Return -1 if the result does not fit. */
int adopt_menu(char *, size_t, char, int, const char *, const char *, const char *const *,
    size_t);
#endif
