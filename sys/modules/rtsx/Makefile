#	$NetBSD$

.include "../Makefile.inc"

.PATH:	${S}/dev/ic ${S}/dev/pci

KMOD=	rtsx
IOCONF=	rtsx.ioconf

SRCS+=	rtsx.c rtsx_5264.c rtsx_pci.c

.include <bsd.kmodule.mk>
