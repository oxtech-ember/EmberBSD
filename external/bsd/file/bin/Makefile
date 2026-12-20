#	$NetBSD: Makefile,v 1.4 2019/12/17 18:59:39 christos Exp $

.include <bsd.own.mk>

.include "../Makefile.inc"

.if ${MKSHARE} != "no"
FILESDIR=	${MFILESDIR}
FILES=		${MFILES}
.endif

PROG=		file
LDADD+=		-lmagic
DPADD+=		${LIBMAGIC} 
PROGDPLIBS	+= ${DPLIBS}
MAN=		file.1 magic.5

CLEANFILES+=	magic.mgc
.if ${MKSHARE} != "no"
realall:	file magic.mgc
.endif

LIBMAGIC!= cd ${.CURDIR}/../lib && ${PRINTOBJDIR}
CPPFLAGS+=-I${LIBMAGIC}

.if ${MKSHARE} != "no"
# file records the input name in rules with an empty description.
# Use the same relative name in every object and source tree.
MAGDIR=	${DIST}/magic/magdir
magic.mgc: ${TOOL_MKMAGIC} ${.PARSEDIR}/Makefile ${MAGDIR} ${MAGDIR}/*
	${_MKTARGET_CREATE}
	@set -e; \
	tmp=$$(${TOOL_MKTEMP} -d .magic.XXXXXX); \
	trap 'rm -rf "$$tmp"' 0; \
	ln -s ${MAGDIR:Q} "$$tmp/magdir"; \
	(cd "$$tmp" && ${TOOL_MKMAGIC} -C -m magdir); \
	mv "$$tmp/magdir.mgc" ${.TARGET:Q}

.else
magic.mgc:
.endif

.include <bsd.prog.mk>
