/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: sys/cdefs_elf.h (the link set macros), kern/subr_kobj.c and
 * modules/xldscripts/kmodule of this tree; the GPL original was not read.
 *
 * The parameters of the driver (module_param_named) are entries of the link set linux_module_param_info, but the
 * module loader makes no edges for the link set of a module (__start_link_set_X and __stop_link_set_X exist only in a
 * kernel that has such entries itself; the kmodule linker script defines none).  This file is first among the objects
 * of the module and drm618_i915_params_tail.c last: the entries of the files between them are the entries
 * between the two entries here (the linker merges the sections of the objects in the order of the command line).
 * drm618_i915_module.c checks that, and refuses to load when the table is not what it expects.
 */

#include <sys/cdefs.h>
#include <sys/param.h>

#include <linux/moduleparam.h>

static struct linux_module_param_info head_info = { .dname = "(head)" };
__link_set_add_data(linux_module_param_info, head_info);

struct linux_module_param_info *const *drm618_i915_params_head(void);

struct linux_module_param_info *const *
drm618_i915_params_head(void)
{

	return (struct linux_module_param_info *const *)&__link_set_linux_module_param_info_sym_head_info;
}
