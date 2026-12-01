# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# Test module for the 6.18 DRM core and its helpers loaded as modules
# (drmkms618, drmkms618_sched, drmkms618_ttm): modload runs the checks of
# ember/tests/drm2-sched.c and drm2-ttm-*.c against the real modules and
# fails with EIO if any check fails.  Not part of the default module set;
# build with
#	nbmake-<arch> -C sys/modules/drmkms618_test dependall

.include "../Makefile.inc"

.PATH: ${S}/../ember/tests
.PATH: ${S}/external/bsd/drm2/drm618

KMOD=	drmkms618_test

.include "../drmkms618/Makefile.inc"

SRCS+=	drmkms618_test.c
SRCS+=	drm2-lockfix.c
SRCS+=	drm2-lockfree.c
SRCS+=	drm2-sched.c
SRCS+=	drm2-ttm.c
SRCS+=	drm2-gemfb.c
SRCS+=	drm2-sg.c
SRCS+=	drm2-dmasg.c
SRCS+=	drm2-shmem.c
SRCS+=	drm2-simplekms.c
SRCS+=	drm2-printf.c
SRCS+=	drm2-memfill.c
SRCS+=	drm2-i915-layer.c
SRCS+=	drm2-i915-layer-c.c

# The definitions that the i915 driver needs and that are not general Linux interfaces (drm618_i915_layer.c): the file that
# the module i915drm618 links, compiled here with the include path and the options of the driver, so that the checks run the
# very code of the driver.
SRCS+=	drm618_i915_layer.c
SRCS+=	drm618_i915_checks.c
SRCS+=	drm618_i915_glue.c
SRCS+=	drm2-i915-glue.c
SRCS+=	drm2-i915-attach.c
SRCS+=	drm2-i915-checks.c
.for f in drm618_i915_layer.c drm618_i915_checks.c drm618_i915_glue.c drm2-i915-glue.c drm2-i915-attach.c drm2-i915-checks.c
.for d in . display gem gt gt/uc soc
CPPFLAGS.${f}+=	-I${S}/external/bsd/drm2/dist618/drm/i915/${d}
.endfor
CPPFLAGS.${f}+=	-include ${S}/external/bsd/drm2/drm618/include/i915drm618_prefix.h
COPTS.${f}+=	-Wno-missing-prototypes -Wno-pointer-arith -Wno-shadow -Wno-format -Wno-write-strings -Wno-cast-qual -Wno-sign-compare -Wno-initializer-overrides
# The seam that puts an opregion image in (drm618_opregion_asls_hook) exists in the copy of the layer file that this module has,
# not in the one of i915drm618.
.if ${f} == "drm618_i915_layer.c"
CPPFLAGS.${f}+=	-DDRM618_TESTSEAM=1
.endif
.endfor

# A build that leaves a disabled tasklet queued when the module is loaded (nbmake ... T618_LEAVE_TASKLET=1): the core module must then
# refuse to unload (EBUSY and a console line) instead of waiting for ever.  The tasklet and its memory are never freed: for a throw away guest.
.if defined(T618_LEAVE_TASKLET)
CPPFLAGS.drm2-i915-layer-c.c+=	-DT618_LEAVE_TASKLET
.endif

# The kernel of the build has LOCKDEBUG when it is the debug configuration: the checks say which kind of kernel they ran on.
.if ${EMBER_KERNEL_CONFIG:U:M*_DEBUG}
CPPFLAGS.drm2-lockfree.c+=	-DT618_LOCKDEBUG_KERNEL=1
.endif

WARNS=	3

.include <bsd.kmodule.mk>
