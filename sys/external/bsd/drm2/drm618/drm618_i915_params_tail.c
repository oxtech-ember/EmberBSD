/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  The last entry of the link set linux_module_param_info of the module i915drm618, see
 * drm618_i915_params_head.c: this file is the last of the objects of the module.
 */

#include <sys/cdefs.h>
#include <sys/param.h>

#include <linux/moduleparam.h>

static struct linux_module_param_info tail_info = { .dname = "(tail)" };
__link_set_add_data(linux_module_param_info, tail_info);

struct linux_module_param_info *const *drm618_i915_params_tail(void);

struct linux_module_param_info *const *
drm618_i915_params_tail(void)
{

	return (struct linux_module_param_info *const *)&__link_set_linux_module_param_info_sym_tail_info;
}
