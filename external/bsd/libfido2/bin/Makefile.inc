#	$NetBSD: Makefile.inc,v 1.5 2025/10/19 00:59:58 riastradh Exp $

.include "${.PARSEDIR}/../Makefile.inc"

.PATH: ${DIST}/tools ${DIST}/man ${DIST}/openbsd-compat
# openbsd-compat.h gives the tools <unistd.h> only with HAVE_GETOPT;
# libc has getopt(3).
CPPFLAGS+=-DHAVE_GETOPT

LDADD+=-lfido2 -lcbor -lusbhid -lcrypto -lz -lm
DPADD+=${LIBFIDO2} ${LIBCBOR} ${LIBUSBHID} ${LIBCRYPTO} ${LIBZ} ${LIBM}
