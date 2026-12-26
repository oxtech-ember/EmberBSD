/*	$NetBSD$	*/

/*
 * Copyright (c) 2026 The aiBSD contributors
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * FreeBSD's libc headers that describe the locale files include their
 * private xlocale header; localedef needs none of it, and its
 * bootstrap header stands in for the part it does need.
 */
#include "bootstrap_xlocale_private.h"
