# SPDX-License-Identifier: BSD-2-Clause
PROG=	ember-update
SRCS=	main.c handoff.c state.c health.c slots.c release.c schedule.c delivery.c catalog.c package.c store.c desktop.c verify.c local.c adopt.c setdelta.c consent.c
MAN=	ember-update.8
NLS=	ru_RU.UTF-8.msg
.PATH: ${.CURDIR}/nls
LDADD+=	-lfetch -lssl -lcrypto -lz
DPADD+=	${LIBFETCH} ${LIBSSL} ${LIBCRYPTO} ${LIBZ}

.include <bsd.own.mk>
.include "${NETBSDSRCDIR}/common/lib/libemberupdate/Makefile.inc"

# The base zstd library is private; link it into the program.
CPPFLAGS+= -I${NETBSDSRCDIR}/external/bsd/zstd/dist/lib
PROGDPLIBS+= zstd ${NETBSDSRCDIR}/external/bsd/zstd/lib
.include <bsd.prog.mk>
