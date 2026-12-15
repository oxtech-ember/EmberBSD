# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.

.include "../Makefile.inc"
.include "../drmkms618/Makefile.inc"

KMOD=	efidrm618
WARNS=	3

.PATH:	${S}/external/bsd/drm2/efidrm
SRCS+=	efidrm.c
CPPFLAGS+=	-DEFIDRM_CORE618

.if !empty(EMBER_KERNEL_OBJDIR:U)
DPSRCS+=	efidrm_kver.h
CLEANFILES+=	efidrm_kver.h efidrm_kver.h.tmp
CPPFLAGS+=	-I${.OBJDIR}

efidrm_kver.h: ${EMBER_KERNEL_OBJDIR}/vers.c ${.CURDIR}/../efidrm/kver.awk
	${_MKTARGET_CREATE}
	${TOOL_AWK} -f ${.CURDIR}/../efidrm/kver.awk ${.ALLSRC:[1]} \
	    > ${.TARGET}.tmp
	mv -f ${.TARGET}.tmp ${.TARGET}
efidrm.o: efidrm_kver.h
.endif

.include <bsd.kmodule.mk>
