# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# A stand-in pci_driver for a guest without an Intel display (see ember/tests/drm2-fakedrv.c): the analogue for the check of the
# way i915drm618 gets the display function from the console driver.  Not part of the default module set; build with
#	nbmake-<arch> -C sys/modules/drmkms618_fakedrv dependall

.include "../Makefile.inc"

.PATH: ${S}/../ember/tests

KMOD=	i915fake618

.include "../drmkms618/Makefile.inc"

SRCS+=	drm2-fakedrv.c

# struct pci_driver and the registry are declared for the i915 files (i915drm618_dev.h): the same include path and prefix
.for d in . display gem gt gt/uc soc
CPPFLAGS.drm2-fakedrv.c+=	-I${S}/external/bsd/drm2/dist618/drm/i915/${d}
.endfor
CPPFLAGS.drm2-fakedrv.c+=	-include ${S}/external/bsd/drm2/drm618/include/i915drm618_prefix.h
COPTS.drm2-fakedrv.c+=	-Wno-missing-prototypes -Wno-pointer-arith -Wno-shadow -Wno-format -Wno-write-strings -Wno-cast-qual -Wno-sign-compare -Wno-initializer-overrides

WARNS=	3

.include <bsd.kmodule.mk>
