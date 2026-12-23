# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# Test module for the display code of nouveau618: modload runs
# ember/tests/drm2-nouveau-kms.c, which prints the words that the display
# functions of the loaded module write to their channels.  It needs no GPU.
# Not part of the default module set; build with
#	nbmake-amd64 -C sys/modules/nouveau618_test dependall
# for the same kernel (the same variables) and against the same display headers
# as the nouveau618 that it is loaded with.

.include "../Makefile.inc"

.PATH: ${S}/../ember/tests

KMOD=	nouveau618_test

.include "../drmkms618/Makefile.inc"

.if ${MACHINE_ARCH} != "x86_64"
.error nouveau618_test currently requires the amd64 DRM 6.18 kernel
.endif

# The include path and the definitions of sys/modules/nouveau618/Makefile: the
# test reads the structures of the driver.
DRM618= ${S}/external/bsd/drm2/drm618
NOUVEAU_SRC= ${S}/external/bsd/drm2/dist618/drm/nouveau
NOUVEAU_PORT= ${DRM618}/nouveau
CPPFLAGS+=	-DCONFIG_NOUVEAU_EMBER_GB20X_ONLY=1
CPPFLAGS+=	-DCONFIG_NOUVEAU_DEBUG=5 -DCONFIG_NOUVEAU_DEBUG_DEFAULT=3
CPPFLAGS+=	-DNACPICA=1 -I${S}/external/bsd/acpica/dist/include
CPPFLAGS+=	-I${S}/external/mit/xen-include-public/dist
CPPFLAGS+=	-I${NOUVEAU_PORT}/include -I${NOUVEAU_PORT}/include/nvkm
CPPFLAGS+=	-I${NOUVEAU_PORT}/nvkm -I${NOUVEAU_PORT}
CPPFLAGS+=	-I${NOUVEAU_SRC}/include -I${NOUVEAU_SRC}/include/nvkm
CPPFLAGS+=	-I${NOUVEAU_SRC}/nvkm -I${NOUVEAU_SRC}/nvkm/subdev/gsp
CPPFLAGS+=	-I${NOUVEAU_SRC} -include ${DRM618}/include/drm618_nouveau_prefix.h
CPPFLAGS+=	-include ${NOUVEAU_PORT}/include/drm618_nouveau_kms.h
CPPFLAGS+=	-iquote ${NOUVEAU_PORT}/dispnv50 -iquote ${NOUVEAU_SRC}/dispnv50
CWARNFLAGS+=	-Wno-sign-compare -Wno-pointer-arith -Wno-shadow -Wno-cast-qual
CWARNFLAGS+=	-Wno-error=format -Wno-error=unused-function
CWARNFLAGS+=	-Wno-error=incompatible-pointer-types-discards-qualifiers

SRCS+=	drm2-nouveau-kms.c

WARNS=	3

.include <bsd.kmodule.mk>
