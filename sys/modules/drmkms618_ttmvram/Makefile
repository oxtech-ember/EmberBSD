# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# A TTM driver for the test of GEM mappings of VRAM (ember/tests/drm2-ttm-vram.c)
# on the QEMU device bochs-display.  Not part of the default module set; build with
#	nbmake-<arch> -C sys/modules/drmkms618_ttmvram dependall
# and load drmkms618 and drmkms618_ttm first.

.include "../Makefile.inc"

.PATH: ${S}/../ember/tests

KMOD=	ttmvram618

.include "../drmkms618/Makefile.inc"

SRCS+=	drm2-ttm-vram.c

CPPFLAGS+=	-I${S}/../ember/tests

WARNS=	3

.include <bsd.kmodule.mk>
