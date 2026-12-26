#	$NetBSD$
#
# Copyright (c) 2026 The aiBSD contributors
# SPDX-License-Identifier: BSD-2-Clause

# localedef(1), from FreeBSD.  The same Makefile builds the host tool
# (tools/localedef), which compiles the LC_COLLATE data during the build.

WARNS?=	3

.ifndef HOSTPROG
.include <bsd.own.mk>
.endif

LOCALEDEF_DIST=	${NETBSDSRCDIR}/external/bsd/freebsd-locale/dist
.PATH:	${NETBSDSRCDIR}/external/bsd/freebsd-locale/bin/localedef \
	${LOCALEDEF_DIST}/usr.bin/localedef

PROG=	localedef
SRCS=	charmap.c collate.c ctype.c localedef.c messages.c monetary.c \
	numeric.c parser.y scanner.c time.c
# wide.c is this directory's: see the comment at its top.
SRCS+=	wide.c
YHEADER=	1

BINDIR=	/usr/bin
MAN=	localedef.1

# FreeBSD's sources cast away const and index tables with char.
CWARNFLAGS+=	-Wno-cast-qual -Wno-char-subscripts

# bootstrap/ holds FreeBSD's headers for building outside FreeBSD;
# include/ the two FreeBSD headers neither system has.
CPPFLAGS+=	-I. -I${LOCALEDEF_DIST}/usr.bin/localedef \
		-I${LOCALEDEF_DIST}/usr.bin/localedef/bootstrap \
		-I${NETBSDSRCDIR}/external/bsd/freebsd-locale/bin/localedef/include \
		-I${LOCALEDEF_DIST}/lib/libc/locale \
		-I${LOCALEDEF_DIST}/lib/libc/stdtime

.ifdef HOSTPROG
# The sources do not include nbtool_config.h themselves.
HOST_CPPFLAGS+=	-include nbtool_config.h
.else
.include <bsd.prog.mk>
.endif
