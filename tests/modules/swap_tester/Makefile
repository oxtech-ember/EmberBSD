.include <bsd.own.mk>

KMOD=		swap_tester
KMODULEDIR=	${TESTSBASE}/modules/${KMOD}
SRCS=		swap_tester.c
CPPFLAGS+=	-DVMSWAP

ATFFILE=	no
NOMAN=		# defined

.include <bsd.test.mk>
.include <bsd.kmodule.mk>
