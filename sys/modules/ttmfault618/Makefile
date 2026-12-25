# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# A TTM driver without hardware for the page fault test of drmkms618 (see
# ember/tests/drm2-ttm-fault.c).  Not part of the default module set; build with
#	nbmake-<arch> -C sys/modules/ttmfault618 dependall

.include "../Makefile.inc"

.PATH: ${S}/../ember/tests

KMOD=	ttmfault618

.include "../drmkms618/Makefile.inc"

SRCS+=	drm2-ttm-fault.c

COPTS.drm2-ttm-fault.c+=	-Wno-missing-prototypes -Wno-unused-parameter

WARNS=	3

.include <bsd.kmodule.mk>
