# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.

KMOD=	nouveau618
WARNS=	3
.include "../Makefile.inc"

IOCONF=	nouveau618.ioconf
LN?=	ln
.include "../drmkms618/Makefile.inc"

.if ${MACHINE_ARCH} != "x86_64"
.error nouveau618 currently requires the amd64 DRM 6.18 kernel
.endif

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
CFLAGS+=	-ffunction-sections -fdata-sections
CWARNFLAGS+=	-Wno-sign-compare -Wno-pointer-arith
# Preserve Linux format diagnostics and unused inline functions during import.
CWARNFLAGS+=	-Wno-error=format -Wno-error=unused-function
LDFLAGS+=	-Wl,--gc-sections

COPTS.nouveau_connector.c+=	-Wno-error=cast-qual
COPTS.nvif_fifo.c+=	-Wno-error=gnu-variable-sized-type-not-at-end
COPTS.nvkm_falcon_base.c+=	-Wno-error=cast-qual
COPTS.nvkm_falcon_gm200.c+=	-Wno-error=cast-qual
COPTS.nvkm_falcon_gp102.c+=	-Wno-error=cast-qual

.PATH:	${DRM618}
SRCS+=	drm618_nouveau_module.c
SRCS+=	drm618_nouveau_shm.c
SRCS+=	drm618_nouveau_kms.c
SRCS+=	drm618_nouveau_perf.c

# Give each object a unique name so similarly named source files stay separate.
# The source directory remains in the quote include path for every object.
NOUVEAU_FILES!=	cat ${.CURDIR}/sources
.for source in ${NOUVEAU_FILES}
SRCS+=	${source:S/\//_/g}
DPSRCS+= ${source:S/\//_/g}
CLEANFILES+= ${source:S/\//_/g}
CPPFLAGS.${source:S/\//_/g}+= -iquote ${NOUVEAU_PORT}/${source:H} -iquote ${NOUVEAU_SRC}/${source:H}
COPTS.${source:S/\//_/g}+= -Wno-error=shadow -Wno-error=incompatible-pointer-types-discards-qualifiers
${source:S/\//_/g}: ${NOUVEAU_SRC}/${source}
	${_MKTARGET_CREATE}
	${LN} -sf ${.ALLSRC:[1]} ${.TARGET}
.endfor

.include <bsd.kmodule.mk>

# Keep the module registration and Linux parameter tables during section GC.
KMODSCRIPT=	${.CURDIR}/nouveau618.ld
${PROG}: ${KMODSCRIPT}
