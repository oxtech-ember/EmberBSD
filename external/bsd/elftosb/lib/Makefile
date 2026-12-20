# $NetBSD: Makefile,v 1.9 2013/05/03 18:37:54 matt Exp $

.include <bsd.own.mk>
.include <bsd.endian.mk>

.if ${MACHINE_CPU} == "arm" && ${TARGET_ENDIANNESS} == "1234"

LIBISPRIVATE=	yes
LIB=		elftosb
.include "sources.mk"
.include <bsd.lib.mk>
.else
.include <bsd.subdir.mk>
.endif

