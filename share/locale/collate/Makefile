#	$NetBSD$
#
# Copyright (c) 2026 The aiBSD contributors
# SPDX-License-Identifier: BSD-2-Clause
#
# LC_COLLATE for each locale, compiled by localedef(1) from FreeBSD's
# collation data.  Makefile.collate says which source and charmap each
# locale takes; gen_collate.py writes it.

NOMAN=	# defined

.include <bsd.own.mk>
.include <bsd.endian.mk>

COLLDIST=	${NETBSDSRCDIR}/external/bsd/freebsd-locale/dist
COLLSRCDIR=	${COLLDIST}/share
COLLMAPDIR=	${COLLDIST}/tools/tools/locale/etc/final-maps

.include "${.CURDIR}/Makefile.collate"

.if ${TARGET_ENDIANNESS} == "4321"
LOCALEDEF_ENDIAN=	-b
.else
LOCALEDEF_ENDIAN=	-l
.endif

# FreeBSD's eucKR charmap is CP949 (UHC); keep the entries that are
# EUC-KR, the encoding libc implements.
map.eucKR: ${COLLMAPDIR}/map.eucKR
	${_MKTARGET_CREATE}
	${TOOL_SED} -E -e '/^<[^>]*>[[:space:]]*\\x/{' \
	    -e '/^<[^>]*>[[:space:]]+(\\x[0-7][0-9a-fA-F]|(\\x([aA][1-9a-fA-F]|[b-fB-F][0-9a-fA-F])){2})[[:space:]]*$$/!d' \
	    -e '}' < ${.ALLSRC} > ${.TARGET}.tmp && mv ${.TARGET}.tmp ${.TARGET}
CLEANFILES+=	map.eucKR

.for locale in ${COLLATE_LOCALES}
.if ${COLLMAP_${locale}} == "eucKR"
_COLLMAP_${locale}=	map.eucKR
.else
_COLLMAP_${locale}=	${COLLMAPDIR}/map.${COLLMAP_${locale}}
.endif
${locale}.LC_COLLATE: ${COLLSRCDIR}/${COLLSRC_${locale}}.src \
    ${_COLLMAP_${locale}}
	${_MKTARGET_CREATE}
	${TOOL_LOCALEDEF} ${LOCALEDEF_ENDIAN} -D -U \
	    -i ${COLLSRCDIR}/${COLLSRC_${locale}}.src \
	    -f ${_COLLMAP_${locale}} ${.OBJDIR}/${locale} >/dev/null
FILES+=				${locale}.LC_COLLATE
FILESDIR_${locale}.LC_COLLATE=	${LOCALEDIR}/${locale}
FILESNAME_${locale}.LC_COLLATE=	LC_COLLATE
.endfor

CLEANFILES+=	${FILES}
FILESOWN=	${LOCALEOWN}
FILESGRP=	${LOCALEGRP}
FILESMODE=	${LOCALEMODE}

realall: ${FILES}

.include <bsd.prog.mk>
